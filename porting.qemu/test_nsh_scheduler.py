"""Measure production repaint callbacks after QMP clicks, separately from P5 timings.

Run --instrument in a disposable source copy, rebuild NSH, then run --hvf
--output DIR. Logs include the time spent in diagnostic serial output. The
widget count is accepted batch calls, not libx IPC or display completions.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, click, image, machine, qmp, wait_for


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError("Expected one probe anchor " + old)
    return text.replace(old, new)


def instrument():
    folder = PORT.parent / "system/xwin/apps/nsh"
    main, widgets = folder/"main.c", folder/"widgets.cpp"
    src = main.read_text()
    if "P6_FRAME" in src:
        raise ValueError("Already instrumented")
    src = once(src, "static bool damage_staged;", """static bool damage_staged;
static unsigned p6_click;
static uint64_t p6_start;
unsigned p6_batches, p6_empty;""")
    src = once(src, "changed = nsh_press(p.x, p.y);", """++p6_click;
        kernel_tic_nsec(&p6_start);
        changed = nsh_press(p.x, p.y);""")
    src = once(src, "nsh_render(g->w, g->h);", r"""uint64_t p6_begin=0,p6_end=0;
    p6_batches=p6_empty=0;
    kernel_tic_nsec(&p6_begin);
    nsh_render(g->w, g->h);
    kernel_tic_nsec(&p6_end);
    printf("P6_FRAME %u %d %u %u %llu %llu\n",p6_click,desktop_id(win),
        p6_batches,p6_empty,(unsigned long long)(p6_end-p6_begin),
        (unsigned long long)(p6_end-p6_start));""")
    w = once(widgets.read_text(), "graph_t *nsh_shader_target(void);",
             "extern unsigned p6_batches, p6_empty;\ngraph_t *nsh_shader_target(void);")
    w = once(w, "++t->batchFrames;", "++p6_batches; if (!pixels) ++p6_empty;\n    ++t->batchFrames;")
    main.write_text(src)
    widgets.write_text(w)


OBSERVER = """
const p6Install=installDesktop;
globalThis.installDesktop=(modules,api)=>{
  p6Install(modules,api);
  let other;
  globalThis.inspectGalleryFrame=nodes=>{
    const target=nodes.find(n=>n.visible[0]>=232 && n.visible[2] && n.visible[3] &&
      (n.label==="Notifications" || n.props.accessibilityLabel==="Notifications"));
    if(!target)return;
    const [left,top]=nativeDesktop("state",0);
    const [x,y,w,h]=target.visible;
    nativeLog("P6_TARGET "+Math.round(left+x+w/2)+" "+Math.round(top+y+h/2));
    if(globalThis.p6Multi && !other)
      other=modules["nsh/desktop"].Window.open(()=>api.h("View",{style:{flex:1,backgroundColor:"#2769a5"}}),
        {id:"p6-secondary",defaultSize:{width:260,height:140},defaultPosition:{x:100,y:250}});
  };
};
"""


def frames(text):
    keys = ["seq", "window", "batches", "empty", "render_ns", "since_click_ns"]
    return [dict(zip(keys, map(int, match))) for match in
            re.findall(r"P6_FRAME (\d+) (\d+) (\d+) (\d+) (\d+) (\d+)", text)]


def exercise(proc, log, args, multi):
    deadline = time.monotonic() + args.timeout
    for marker in ["NSH_GALLERY_READY", "P6_TARGET ", "P6_FRAME 0 0 "]:
        wait_for(proc, log, marker, deadline)
    if multi:
        wait_for(proc, log, "P6_FRAME 0 1 ", deadline)
    time.sleep(1)
    start = log.read_text(errors="replace")
    x, y = map(int, re.findall(r"P6_TARGET (\d+) (\d+)", start)[-1])
    records = []
    for i in range(1, args.clicks+1):
        offset = len(log.read_text(errors="replace"))
        click(proc, x, y)
        wait_for(proc, log, f"P6_FRAME {i} 0 ", deadline)
        time.sleep(.35)
        text = log.read_text(errors="replace")
        segment = text[offset:]
        expected = "off" if i % 2 else "on"
        if (re.findall(r"NSH_SWITCH checked=(\d+)", segment) != [str(1-i%2)]
                or "=Notifications: "+expected not in segment):
            raise RuntimeError(f"Missing switch transition {i} to {expected}")
        rows = [r for r in frames(segment) if r["seq"] == i]
        if not any(r["window"] == 0 and r["batches"] > r["empty"] for r in rows):
            raise RuntimeError(f"No main window widget update for switch transition {i}")
        time.sleep(.35)
        idle = frames(log.read_text(errors="replace")[len(text):])
        records.append(dict(seq=i, observed=expected, frames=rows, idle=idle,
                            preceding=[r for r in frames(segment) if r["seq"] != i]))
    return records


def run(args, name):
    log = args.output / (name+".log")
    log.write_text("")
    multi = name == "multi"

    def prepare(res):
        with (res/"desktop.js").open("a") as out:
            out.write("\n;globalThis.p6Multi="+json.dumps(multi)+";\n"+OBSERVER)

    with tempfile.TemporaryDirectory() as tmp:
        cmd = machine(image(Path(tmp), prepare), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("tcg", "hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("Missing QMP greeting")
                qmp(proc, "qmp_capabilities")
                records = exercise(proc, log, args, multi)
            finally:
                proc.terminate()
    rows = [frame for record in records for frame in record["frames"]]
    summary = dict(case=name, clicks=len(records), callbacks=len(rows),
                   secondary=sum(r["window"] != 0 for r in rows),
                   batches=sum(r["batches"] for r in rows),
                   empty=sum(r["empty"] for r in rows),
                   idle=sum(len(r["idle"]) for r in records),
                   preceding=sum(len(r["preceding"]) for r in records))
    (args.output/(name+".json")).write_text(json.dumps(dict(summary=summary, clicks=records), indent=2)+"\n")
    print("P6_OK", json.dumps(summary), flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--instrument", action="store_true")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=70)
    parser.add_argument("--clicks", type=int, default=6)
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    if args.instrument:
        instrument()
    elif not args.output or args.clicks < 2:
        parser.error("Use --output DIR and at least two clicks")
    else:
        args.output.mkdir(parents=True, exist_ok=True)
        for name in ["single", "multi"]:
            run(args, name)
