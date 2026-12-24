"""Exercise /apps/xprocs/xprocs on the 2560x1440 HiDPI Misa desktop.

Build virt with NSH=yes. The guest runs the installed launcher, TSX and
native sampler. The temporary runtime records actual Widget++ painting,
hit tests and EditLine values without synthesizing application events.
Use --output DIR to save the screenshots and serial log.
"""
import argparse
import nsh_ramfb
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, button, click, controls, move, pixel, qmp
from test_nsh_gallery import machine, wait_for

# NSH enables its existing render-tree inspector when nativeLog is present.
# Save visible labels and real kernel snapshot IDs to guest RAM. session runs
# cat only *after* a normal close, so it cannot affect samples during the test.
OBSERVER = r"""
;(() => {
  let sample=0, data, last=0, history="", paused=false;
  const read=globalThis.nativeProcessSnapshot;
  globalThis.nativeProcessSnapshot=()=>{
    data=read();
    ++sample;
    return data;
  };
  const {nativeXwinBatch:batch,nativeXwinEvent:event,nativeXwinEdit:edit,nativeXwinStats:stats}=globalThis;
  if(!batch)throw Error("Missing native widget batch API");
  let kinds={}, ids=[], nativeLabels=[], events=[], edits=[], slots=[];
  let pending;
  globalThis.nativeXwinBatch=(w,h,items,damage,...args)=>{
    if(pending)throw Error("Unobserved batch");
    const before=stats();
    const ok=batch(w,h,items,damage,...args);
    if(!ok)return ok;
    pending={before,items,damage,args,binary:!!items.cmd,direct:items.direct===true};
    return ok;
  };
  // Inspect after the timed flush, before scratch is reused for the next frame.
  function observeBatch(){
    if(!pending)return;
    let {before,items,damage,args,binary,direct}=pending;
    pending=null;
    const now=stats();
    if(globalThis.nativeXwinDirect===1 && (!direct || !binary || (items.length && 0 in items)))
      throw Error("Expected direct command traffic");
    if(direct)items=items.snapshot();
    if(binary && (now.commandFrames-before.commandFrames!==1 ||
        now.commandRows-before.commandRows!==now.submitted-before.submitted))
      throw Error("Missing native command submission");
    // Reconstruct only from successful ABI traffic, not from TSX nodes.
    // A retained row is meaningful only at the same slot on the same surface.
    if(args.length===2) {
      const dense=new Array(args[0]).fill(null);
      if(now.sparseFrames-before.sparseFrames!==1 || now.sparseRows-before.sparseRows!==items.length)
        throw Error("Missing sparse native submission");
      for(const row of items)dense[row[0]]=row;
      items=dense;
    }
    let retained=0;
    slots=items.map((row,i)=>{
      if(row===null) {
        if(damage===null || !slots[i])throw Error("Missing retained widget");
        retained++;
        return slots[i];
      }
      return {type:row[2],x:row[3],y:row[4],text:row[12]};
    });
    if(now.batchFrames-before.batchFrames!==1 || now.live!==slots.length ||
       now.retained-before.retained!==retained ||
       now.submitted-before.submitted!==slots.length-retained)
      throw Error("Native widget submission mismatch");
    kinds={};nativeLabels=[];ids=[];
    for(const {type,x,y,text} of slots) {
      ids.push(type);
      kinds[type]=(kinds[type]||0)+1;
      if(type==="Label" && x>550 && x<620 && y>560)nativeLabels.push(text);
    }
  }
  globalThis.nativeXwinEvent=(kind,x,y,value)=>{
    const id=event(kind,x,y,value);
    if(id>=0)events.push([kind,ids[id],value]);
    return id;
  };
  globalThis.nativeXwinEdit=(id)=>{
    const value=edit(id);
    edits.push(value);
    return value;
  };
  globalThis.nativeLog=()=>{};
  globalThis.inspectGalleryFrame=nodes=>{
    observeBatch();
    // Guest tty output has a bounded queue. Keep one frame per sample
    // or input, and include the process table only on entering pause.
    if(!data || (sample===last && !events.length && !edits.length))return;
    last=sample;
    const visible=nodes.filter(n=>n.label && n.visible[2]>0 && n.visible[3]>0);
    const labels=visible.map(n=>n.label).filter((label,i)=>i===0 ||
      /^(?:Paused|Live)$|^History|Core 0|No matching processes|\/drivers\/xserverd/.test(label));
    const pids=visible.filter(n=>n.box[0]>550 && n.box[0]<620 &&
        n.box[1]>560 && /^\d+$/.test(n.label)).map(n=>Number(n.label));
    const {types,...totals}=stats();
    const widget={kinds,events,edits,stats:totals,canvas:types.Canvas.painted,
        bound:pids.every(pid=>nativeLabels.includes(String(pid)))};
    const state={sample,pids,labels,widget,cpu:data.cpu,ram:data.memUsed,total:data.memTotal,
        cores:data.cores.length};
    if(!paused && labels.includes("Paused")){
      state.rows=data.processes.map(p=>[p.pid,p.name,p.core,p.memory]);
      paused=true;
    }
    const line=JSON.stringify(state).replace(/[^\x20-\x7e]/g,
        c=>"\\u"+c.charCodeAt(0).toString(16).padStart(4,"0"));
    if(history.length>55000)return;
    events=[]; edits=[];
    history+="XPROCS_FRAME "+line+"\n";
    const text=history+"XPROCS_DONE\n";
    const b=new Uint8Array(text.length);
    for(let i=0;i<text.length;i++)b[i]=text.charCodeAt(i);
    nativeStandard("writeFile","/tmp/nsh/xprocs",b.buffer);
  };
})();
"""


def image(work, layout):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    for file in ["xprocs/res/App.tsx", "nsh/res/runtime.js", "nsh/res/api.js", "nsh/res/desktop.js"]:
        if (root / "apps" / file).read_bytes() != (PORT.parent / "system/xwin/apps" / file).read_bytes():
            raise RuntimeError(f"Rebuild with NSH=yes to update {file}")
    if not layout:
        with (root / "apps/nsh/res/api.js").open("a") as js:
            js.write(OBSERVER)
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    dump = '' if layout else ' "/bin/cat /tmp/nsh/xprocs"'
    init.write_text(profile.replace(session, "") + "\n@/bin/sleep 3\n"
                    f"@/bin/session -t /dev/tty0 /apps/xprocs/xprocs{dump}\n")
    disk = work / "xprocs.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def check_widgets(frames):
    widgets = [f["widget"] for f in frames]
    for w in widgets:
        stats = w["stats"]
        if stats["windows"] != 1 or not stats["live"] or not stats["painted"]:
            raise RuntimeError(f"No live Widget++ tree: {stats}")
        if not w["bound"]:
            raise RuntimeError("Rendered process IDs missing from Widget++ labels")
    required = {"View", "Label", "Button", "EditLine", "List", "Scroll", "Canvas"}
    if not required.issubset(widgets[0]["kinds"]):
        raise RuntimeError(f"Missing Widget++ controls: {widgets[0]['kinds']}")
    stats = widgets[-1]["stats"]
    events = [e for w in widgets for e in w["events"]]
    edits = [v for w in widgets for v in w["edits"]]
    print("Widget++", stats, widgets[0]["kinds"])
    if not stats["reused"] or stats["painted"] <= widgets[0]["stats"]["painted"]:
        raise RuntimeError("Native painting or control reuse was absent")
    if widgets[-1]["canvas"] <= widgets[0]["canvas"]:
        raise RuntimeError("No native Canvas repaint after initial display")
    if not all(stats[k] for k in ("batchFrames","fullFrames","partialFrames","retained","dirtyPixels")):
        raise RuntimeError("Missing full or incremental native widget painting")
    if stats["batchFrames"] != stats["fullFrames"] + stats["partialFrames"] + stats["skippedFrames"]:
        raise RuntimeError("Inconsistent native batch counters")
    if stats["events"] != len(events):
        raise RuntimeError("Native event count differs from dispatched control hits")
    hits = [(kind, control) for kind, control, _ in events]
    for expected, minimum in [(("press", "Button"), 13), (("press", "EditLine"), 1),
                              (("key", "EditLine"), 10), (("scroll", "Scroll"), 2),
                              (("press", "Canvas"), 2)]:
        print(*expected, hits.count(expected))
        if hits.count(expected) < minimum:
            raise RuntimeError(f"Missing native events: {expected}")
    print("EditLine", edits)
    if edits != ["x", "xs", "xse", "xser", "xserv", "xserve", "xserver",
                 "xserverz", "xserver", "xserverd"]:
        raise RuntimeError(f"Unexpected native EditLine values: {edits}")


def check_states(log):
    frames = [json.loads(s.split("XPROCS_FRAME ", 1)[1]) for s in log.read_text().splitlines()
              if "XPROCS_FRAME " in s]
    if not frames:
        raise RuntimeError("No process snapshots")
    for f in frames:
        if not (f["cores"] == 4 and 0 <= f["cpu"] <= 100 and 0 < f["ram"] <= f["total"]):
            raise RuntimeError("Invalid native system data")
    check_widgets(frames)
    if "Live" not in frames[0]["labels"] or "Live" not in frames[-1]["labels"]:
        raise RuntimeError("Expected Live on startup and after leaving history")
    paused = [f for f in frames if "Paused" in f["labels"]]
    if not paused or paused[0]["sample"] < 2 or len({f["sample"] for f in paused}) != 1:
        raise RuntimeError("Pause did not freeze a live sample")
    rows = paused[0]["rows"]
    if not {"xprocs", "xserverd"}.issubset(row[1] for row in rows):
        raise RuntimeError("Missing system processes")
    pids = sorted(pid for pid, _, _, _ in rows)
    core = sorted(pid for pid, _, core_id, _ in rows if core_id == 0)
    server = [pid for pid, name, _, _ in rows if name == "xserverd"]
    count = len(paused[0]["pids"])
    if len(server) != 1 or count < 3 or len(pids) <= count:
        raise RuntimeError("Missing rows, xserverd or second page")

    def details(f):
        return any("/drivers/xserverd" in s for s in f["labels"])

    pending = iter(paused)

    def expect(action, expected, predicate=lambda f: True):
        for f in pending:
            if f["pids"] == expected and predicate(f):
                print(action, expected)
                return
        raise RuntimeError(f"{action}: missing expected visible PID list {expected}")

    by_memory = sorted(rows, key=lambda row: (-row[3], row[0]))
    expect("memory", [row[0] for row in by_memory[:count]])
    expect("descending", pids[::-1][:count])
    expect("ascending", pids[:count])
    expect("next page", pids[count:count*2])
    scroll = [f for f in paused if any(kind == "scroll" for kind, _, _ in f["widget"]["events"])]
    if len(scroll) != 2 or scroll[0]["pids"] not in (pids[:count], pids[2*count:3*count]):
        raise RuntimeError("Mouse wheel did not change the visible process page")
    if scroll[1]["pids"] != pids[count:count*2]:
        raise RuntimeError("Reverse scrolling failed to restore the second page")
    expect("previous page", pids[:count])
    expect("core 0", core[:count], lambda f: any("Core 0" in t for t in f["labels"]))
    expect("all cores", pids[:count])
    expect("no match", [], lambda f: "No matching processes" in f["labels"])
    expect("backspace", server, lambda f: f["labels"][0] == "xserver")
    expect("search", server, lambda f: f["labels"][0] == "xserverd")
    expect("selection", server, details)
    expect("dismiss", server, lambda f: not details(f))
    expect("clear", pids[:count])

    history = [f for f in frames if "History" in f["labels"]]
    stamps = {s for f in history for s in f["labels"] if s.startswith("History ") and ":" in s}
    if (len(stamps) < 2 or history[0]["sample"] <= paused[-1]["sample"]
            or frames[-1]["sample"] <= history[-1]["sample"]):
        raise RuntimeError("History navigation or return to live sampling failed")
    print("XPROCS_OK", frames[-1]["sample"], "samples,", len(rows), "processes, history", sorted(stamps))


def exercise(proc, work, out, args):
    log = out / "serial.log"
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic()+args.timeout
    wait_for(proc, log, "nsh: loaded /apps/xprocs/res/App.tsx", deadline)

    def frame():
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError("Expected 2560x1440 guest display")
        return data

    move(proc, 2370, 1150)
    while time.monotonic() < deadline:
        title = controls(frame())
        if title:
            break
        time.sleep(.2)
    else:
        raise RuntimeError("No xprocs window")
    # Misa's middle title button is 49 px from the client left edge.
    left, top = title[0]-49, title[1]+19

    if args.ramfb:
        sampler = nsh_ramfb.Sampler(proc,work,log,(left,top,1800,1110))

    def tap(x, y):
        move(proc, left+2*x, top+2*y)
        button(proc, True)
        button(proc, False)
        move(proc, 2370, 1150)

    def shot(name):
        time.sleep(.3)
        data = frame()
        qmp(proc, "screendump", filename=str(out / (name+".png")), format="png")
        print(name, flush=True)
        return b"".join(data[3*(W*y+left+44):3*(W*y+left+1796)]
                        for y in range(top+132, top+1110))

    if args.layout:
        time.sleep(3)
        shot("window")
        click(proc, (title[0]+28, title[1]))
        time.sleep(1)
        shot("maximized")
        enlarged = controls(frame())
        if not enlarged or enlarged[0] >= 80:
            raise RuntimeError("Maximize failed")
        click(proc, (enlarged[0]+28, enlarged[1]))
        time.sleep(1)
        shot("restored")
        if controls(frame()) != title:
            raise RuntimeError("Window did not return to its original location")
        move(proc, left+1836, top+1201)
        button(proc, True)
        move(proc, left+1550, top+1000)
        move(proc, left+1196, top+796)
        button(proc, False)
        move(proc, 2370, 1150)
        time.sleep(1)
        shot("narrow")
        data = frame()
        # The compact cards sit side by side above the condensed table.
        # Check both colors, the last column, and the new client edges.
        paper = b"\xf3\xf8\xf6"
        if (pixel(data, left+100, top+166) != b"\x12\x4c\x43" or
                pixel(data, left+800, top+166) != b"\xeb\xe9\xfd" or
                pixel(data, left+1150, top+406) != b"\xff\xff\xff" or
                pixel(data, left+1190, top+400) != paper or
                pixel(data, left+600, top+790) != paper or
                pixel(data, left+1210, top+400) == paper or
                pixel(data, left+600, top+810) == paper):
            raise RuntimeError("Narrow layout missing")
        print("XPROCS_LAYOUT_OK")
        return

    first = shot("01-open")
    time.sleep(2.3)
    if shot("02-live") == first:
        raise RuntimeError("Dashboard never updated")
    tap(850, 33)
    paused = shot("03-paused")
    time.sleep(2.3)
    if shot("04-still") != paused:
        raise RuntimeError("Dashboard changed while paused")
    # Compare the actual table while its data is frozen. All reversible
    # actions must restore the same pixels, including native text and icons.
    visual_errors = []

    def changed(name, before, expected=None):
        after = shot(name)
        if after == before:
            visual_errors.append(f"{name} left the rendered rows unchanged")
        if expected is not None and after != expected:
            visual_errors.append(f"{name} did not restore the original rows")
        return after

    tap(575, 274)
    memory = changed("05-memory", paused)
    tap(340, 274)
    descending = changed("05-pid-desc", memory)
    tap(340, 274)
    ascending = changed("06-pid-asc", descending)
    tap(870, 580)
    second = changed("07-next", ascending)
    before = second
    for direction in ("wheel-down", "wheel-up"):
        move(proc, left+300, top+700)
        qmp(proc, "input-send-event", events=[
            {"type": "btn", "data": {"button": direction, "down": down}}
            for down in (True, False)])
        move(proc, 2370, 1150)
        before = changed("07-"+direction, before, second if direction == "wheel-up" else None)
    tap(820, 580)
    changed("08-prev", second, ascending)
    tap(145, 221)
    filtered = changed("09-core", ascending)
    tap(54, 221)
    changed("10-all", filtered, ascending)
    tap(640, 33)
    for key in [*"xserverz", "backspace", "d"]:
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": key}], **{"hold-time": 40})
        time.sleep(.18)
        if key == "z":
            empty = changed("11-empty", ascending)
    result = changed("11-search", empty)
    tap(110, 312)
    selected = changed("12-detail", result)
    tap(110, 312)
    changed("13-dismiss", selected, result)
    tap(778, 33)
    changed("14-cleared", result, ascending)
    tap(850, 33)
    time.sleep(2.2)
    shot("15-resumed")
    tap(195, 128)
    past = shot("16-history")
    tap(527, 128)
    if shot("17-recent") == past:
        raise RuntimeError("History cursor did not move")
    tap(852, 32)
    time.sleep(1.4)
    shot("18-now")
    if args.ramfb:
        print("DISPLAY",json.dumps(sampler.finish()))
        drag = nsh_ramfb.motion(proc,work,log)
        print("DRAG",json.dumps(drag))
        title = drag.get("final") or title
    move(proc, title[0]-28, title[1])
    button(proc, True)
    button(proc, False)
    while "XPROCS_DONE" not in log.read_text(errors="replace"):
        if proc.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError("Missing guest render trace")
        time.sleep(.2)
    if visual_errors:
        raise RuntimeError(visual_errors)
    check_states(log)


def run(args, work):
    out = (args.output or work).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log = out / "serial.log"
    log.write_text("")
    cmd = machine(image(work, args.layout), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("tcg", "hvf")
        cmd[4] = "host"
    nsh_ramfb.configure(cmd, work, log, args)
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, work, out, args)
        finally:
            if hasattr(proc,"ramfb"):
                proc.ramfb.close()
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=140)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--layout", action="store_true", help="Run uninstrumented window resize tests")
    parser.add_argument("--ramfb", action="store_true", help="Sample diagnostic virt ramfb pages via shared guest RAM")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path)
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
