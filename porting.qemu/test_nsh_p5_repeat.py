"""Alternate Tree and Scroll states using QMP. Requires nsh_layout_probe.py.
Run with --output DIR [--hvf]. Each successful page records >=20 actual
clicks, each matched to a native hit, changed UI state and timed repaint.
"""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_nsh_gallery import click, image, machine, qmp
from test_nsh_gallery_all import NSH, serial_failure
from test_nsh_gallery_controls import messages

MODULES = {"Tree": "TreeDemo", "Scroll": "Scrolling"}
KINDS = {"Tree": "TreeItem", "Scroll": "Button"}
OBSERVER = r"""
;(() => {
  const inspect=inspectGalleryFrame, [name]=sweepPage;
  let previous;
  globalThis.inspectGalleryFrame=nodes=>{
    inspect(nodes);
    if(!nodes.some(n=>n.props.accessibilityLabel===name && n.props.accessibilityState?.selected))return;
    const body=nodes.filter(n=>n.box[0]>=232);
    const target=(title,kind)=>{
      for(const n of body){
        if(!n.props.onPress || !n.visible[2] || !n.visible[3])continue;
        if(kind && n.props.__control!==kind)continue;
        let found=n.props.accessibilityLabel===title || n.props.__text===title;
        for(let j=n.id+1;!found && j<nodes.length && nodes[j].parent>=n.id;j++)
          found=nodes[j].label===title;
        if(found)return {id:n.id,box:n.visible,expanded:n.props.__meta?.expanded};
      }
    };
    let active, observed, button;
    if(name==="Tree"){
      button=target("views","TreeItem");
      if(!button || typeof button.expanded!=="boolean")return;
      active=button.expanded;
      const child=target("inbox.rs","TreeItem");
      if(!!child!==active)return;
      observed=child?"views / inbox.rs":"views collapsed";
    } else {
      button=target("Tile 1");
      if(!button)return;
      const labels=body.map(n=>n.label||"").join(" ");
      observed=labels.match(/3\.00\s*×\s*zoomed in|1\.00\s*×\s*fit/)?.[0];
      if(!observed)return;
      active=observed.startsWith("3");
    }
    const signature=JSON.stringify({button,active,observed});
    if(previous===signature)return;
    previous=signature;
    nativeLog("P5_STATE "+JSON.stringify({button,active,observed,stats:sweepStats(nodes)}));
  };
})();
"""


def match(text, page, target, active):
    """Only accept observations between a layout stamp and its matching render."""
    hit = state = pending = None
    for line in text.split("\n")[:-1]:
        if "NSH_HIT " in line:
            hit = messages(line+"\n", "NSH_HIT ")[0]
            if (not target or hit["kind"] != "press" or hit["events"] != 1
                    or hit["control"] != KINDS[page] or hit["id"] != target["id"]):
                raise RuntimeError(f"Unexpected hit {hit}, wanted {target}")
        if "NSH_LAYOUT " in line:
            pending = list(map(int, line.split("NSH_LAYOUT ", 1)[1].split()))
            state = None
        if "P5_STATE " in line and (hit or target is None):
            state = messages(line+"\n", "P5_STATE ")[0]
        if "NSH_RENDER " in line and pending and state and state["active"] == active:
            seq, frame, visit, selectors, layout, paint, submit, total = map(
                int, line.split("NSH_RENDER ", 1)[1].split())
            if (pending[:2] != [seq, layout] or pending[-1] or
                    total < visit + selectors + layout + paint + submit):
                raise RuntimeError("Mismatched or rejected timing sample")
            if target and (not state["stats"]["painted"] or not state["stats"]["pixels"]):
                raise RuntimeError("Expected a visible native repaint")
            return dict(frame=frame, seq=seq, hit=hit, state=state, layout_ns=layout,
                        visit_ns=visit, selectors_ns=selectors, paint_ns=paint,
                        submit_ns=submit, render_ns=total)


def exercise(proc, log, page, args):
    def read():
        text = log.read_text(errors="replace")
        failure = serial_failure(text)
        if failure or proc.poll() is not None:
            raise RuntimeError(failure or "QEMU exited")
        return text

    def wait(offset, target, active):
        end = time.monotonic() + (args.timeout if not target else 10)
        while time.monotonic() < end:
            text = read()
            pages = messages(text, "NSH_PAGE ")
            if pages:
                info = pages[-1]
                if info["name"] != page or info["error"] or not info["loaded"]:
                    raise RuntimeError(info)
                record = match(text[offset:], page, target, active)
                if record:
                    return record
            time.sleep(.08)
        raise RuntimeError(f"{page} missing timed update for active={active}, see {log}")

    current = wait(0, None, False)
    time.sleep(.6)  # Let startup reflow settle before resolving the click box.
    states = messages(read(), "P5_STATE ")
    current["state"] = states[-1]
    if current["state"]["active"]:
        raise RuntimeError("Unexpected initial state")
    with (args.output/f"{page}.jsonl").open("w") as out:
        for i in range(2*args.cycles):
            target = current["state"]["button"]
            x, y, w, h = target["box"]
            start = len(read())
            click(proc, 740+round(x+w/2), 367+round(y+h/2))
            record = wait(start, target, i % 2 == 0)
            if record["frame"] <= current["frame"] or record["seq"] <= current["seq"]:
                raise RuntimeError(f"{page} repeated frame or missing input")
            print(json.dumps(dict(page=page, step=i+1, **record)), file=out, flush=True)
            print(page, i+1, record["state"]["observed"], record["layout_ns"],
                  record["render_ns"], flush=True)
            current = record
    read()


def run(page, args):
    def prepare(res):
        runtime = res/"runtime.js"
        if "__layoutAudit(" not in runtime.read_text():
            raise RuntimeError("Missing P5 timing probe")
        with runtime.open("a") as out:
            out.write("\n;globalThis.sweepXwin=true;globalThis.sweepPage=" +
                      json.dumps([page, "demos/"+MODULES[page]]) + ";\n")
            out.write((NSH/"tests/sweep.js").read_text())
            out.write(OBSERVER)

    log = args.output/(page+".log")
    log.write_text("")
    with tempfile.TemporaryDirectory() as tmp:
        cmd = machine(image(Path(tmp), prepare), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("No QMP greeting")
                qmp(proc, "qmp_capabilities")
                exercise(proc, log, page, args)
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--pages", nargs="+", choices=MODULES, default=list(MODULES))
    parser.add_argument("--cycles", type=int, default=10)
    parser.add_argument("--hvf", action="store_true")
    options = parser.parse_args()
    if options.cycles < 10:
        parser.error("Use at least ten cycles")
    options.output.mkdir(parents=True, exist_ok=True)
    for name in options.pages:
        run(name, options)
