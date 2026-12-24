"""QMP follow-up to the 75-page sweep. Run with --output DIR [--hvf]."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_nsh_gallery import capture, click, image, machine, qmp
from test_nsh_gallery_all import NSH, serial_failure


MODULES = {"Menu": "Menus", "Tree": "TreeDemo", "Slider": "Controls"}

# Read rendered frames and native dispatch only. No handler is invoked here.
OBSERVER = r"""
(() => {
  const inspect=inspectGalleryFrame, [name]=sweepPage;
  let previous;
  globalThis.inspectGalleryFrame=nodes=>{
    inspect(nodes);
    if(!nodes.some(n=>n.props.accessibilityLabel===name && n.props.accessibilityState?.selected))return;
    const body=nodes.filter(n=>n.box[0]>=232);
    const labels=body.map(n=>n.label).filter(Boolean);
    const target=(title,kind)=>{
      for(const n of body){
        if(!n.props.onPress || !n.visible[2] || !n.visible[3])continue;
        if(kind && n.props.__control!==kind)continue;
        let found=n.props.accessibilityLabel===title || n.props.__text===title;
        for(let j=n.id+1;!found && j<nodes.length && nodes[j].parent>=n.id;j++)
          found=nodes[j].label===title;
        if(found)return {id:n.id,box:n.visible,...n.props.__meta};
      }
    };
    const state=name==="Menu"
      ? {file:target("File"),item:target("New document","MenuItem"),done:labels.includes("Done: New document")}
      : name==="Tree"
      ? {branch:target("views","TreeItem"),child:target("inbox.rs","TreeItem")}
      : {volume:target("Volume","Slider"),done:labels.includes("Volume: 85")};
    if(!state.file && !state.item && !state.branch && !state.volume)return;
    const signature=JSON.stringify(state);
    if(signature===previous)return;
    previous=signature;
    nativeLog("NSH_STATE "+JSON.stringify({...state,stats:sweepStats(nodes)}));
  };
})();
"""


def messages(text, marker):
    return [json.loads(line.split(marker, 1)[1]) for line in text.split("\n")[:-1] if marker in line]


def exercise(proc, work, log, page, args):
    def wait(offset, expected):
        deadline = time.monotonic() + args.timeout
        while time.monotonic() < deadline:
            text = log.read_text(errors="replace")
            failure = serial_failure(text)
            if failure or proc.poll() is not None:
                raise RuntimeError(failure or "QEMU exited")
            pages = messages(text, "NSH_PAGE ")
            if pages:
                info = pages[-1]
                if info["error"] or not info["loaded"] or info["name"] != page:
                    raise RuntimeError(info)
                for state in messages(text[offset:], "NSH_STATE "):
                    if expected(state):
                        return state
            time.sleep(.12)
        raise RuntimeError("Missing expected rendered state, see " + str(log))

    frames = []

    def frame(state, hits):
        time.sleep(.35)
        filename = f"{page}-{len(frames)}.png"
        capture(proc, work, filename)
        (args.output / filename).write_bytes((work / filename).read_bytes())
        frames.append(dict(image=filename, state=state, hits=hits))

    def step(target, kind, expected, drag=False):
        x, y, w, h = target["box"]
        x += 740
        y += 367 + h // 2
        start = len(log.read_text(errors="replace"))
        if drag:
            def move(ratio):
                qmp(proc, "input-send-event", events=[
                    {"type": "abs", "data": {"axis": axis, "value": round(pos*32767/size)}}
                    for axis, pos, size in (("x", x+ratio*w, 2560), ("y", y, 1440))])
                time.sleep(.24)
            move(.60)
            button = {"button": "left", "down": True}
            qmp(proc, "input-send-event", events=[{"type": "btn", "data": button}])
            time.sleep(.25)
            for i in range(65, 86, 5):
                move(i/100)
            qmp(proc, "input-send-event", events=[{"type": "btn", "data": dict(button, down=False)}])
        else:
            click(proc, x+w//2, y)
        state = wait(start, expected)
        text = log.read_text(errors="replace")[start:]
        hits = [h for h in messages(text, "NSH_HIT ") if h["id"] == target["id"] and
                h["kind"] == ("drag" if drag else "press") and h["control"] == kind and h["events"] == 1]
        if not hits:
            raise RuntimeError("Missing native hit for " + kind)
        if drag:
            phases = [h["value"] for h in hits]
            values = {s["volume"]["value"] for s in messages(text, "NSH_STATE ") if s.get("volume")}
            if phases[0] != 0 or 1 not in phases or phases[-1] != 2 or not any(.6 < v < .85 for v in values):
                raise RuntimeError(f"Missing continuous drag feedback {phases}, values {values}")
        frame(state, hits)
        return state

    if page == "Menu":
        first = wait(0, lambda s: s.get("file") and not s.get("item") and not s["done"])
        frame(first, [])
        opened = step(first["file"], "Button", lambda s: s.get("item") and not s["done"])
        step(opened["item"], "MenuItem", lambda s: s["done"] and not s.get("item"))
    elif page == "Tree":
        first = wait(0, lambda s: not s["branch"]["expanded"] and not s.get("child"))
        frame(first, [])
        opened = step(first["branch"], "TreeItem", lambda s: s["branch"]["expanded"] and s.get("child"))
        step(opened["branch"], "TreeItem", lambda s: not s["branch"]["expanded"] and not s.get("child"))
    else:
        first = wait(0, lambda s: s["volume"]["value"] == .6 and not s["done"])
        frame(first, [])
        step(first["volume"], "Slider", lambda s: s["done"] and s["volume"]["value"] == .85, drag=True)
    failure = serial_failure(log.read_text(errors="replace"))
    if failure:
        raise RuntimeError(failure)
    return frames


def run(page, args):
    def prepare(res):
        with (res / "runtime.js").open("a") as out:
            out.write("\n;globalThis.sweepXwin=true;globalThis.sweepPage=" +
                      json.dumps([page, "demos/" + MODULES[page]]) + ";\n")
            out.write((NSH / "tests/sweep.js").read_text())
            out.write(OBSERVER)

    log = args.output / (page + ".log")
    log.write_text("")
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        cmd = machine(image(work, prepare), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("No QMP greeting")
                qmp(proc, "qmp_capabilities")
                return exercise(proc, work, log, page, args)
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
    parser.add_argument("--hvf", action="store_true")
    options = parser.parse_args()
    options.output.mkdir(parents=True, exist_ok=True)
    failed = False
    with (options.output / "controls.jsonl").open("w") as report:
        for name in options.pages:
            try:
                record = dict(name=name, frames=run(name, options), error="")
            except Exception as exc:
                record = dict(name=name, error=str(exc))
                failed = True
            print(json.dumps(record), file=report, flush=True)
            print(name, record["error"] or "OK", flush=True)
    raise SystemExit(int(failed))
