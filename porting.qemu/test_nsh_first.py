"""Measure first Gallery input to published content without post-load JS probes.
This is a timing cross-check, not an assertion of application semantics.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

import nsh_ramfb
from test_nsh_gallery import image, machine, qmp, click, wait_for
from test_nsh_gallery_all import NSH, serial_failure


def prepare(res, name, module):
    # Save original functions, including the runtime's own event dispatch.
    # Restore them synchronously as soon as actions.js has a visible target.
    with (res / "runtime.js").open("a") as out:
        out.write("\n;globalThis.sweepPage=" + json.dumps([name, module]) + ";\n")
        out.write("""
globalThis.sweepXwin=true;
;(()=>{
  const original={}, log=globalThis.nativeLog;
  for(const key of ["nativeXwinBegin","nativeXwinNode","nativeXwinBatch","nativeXwinEvent",
      "nativeModule","withComponent","nativeText","dragAt","hoverAt","scrollAt","press",
      "keyEvent","inspectGalleryFrame","inspectSecondaryFrame","sweepStats"])
    original[key]=globalThis[key];
  globalThis.nativeLog=msg=>{
    log(msg);
    if(msg.startsWith("NSH_ACTION ") && Number.isFinite(JSON.parse(msg.slice(11)).x)){
      Object.assign(globalThis,original);
      globalThis.nativeLog=msg=>{if(!msg.startsWith("NSH_LABELS"))log(msg)};
      log("NSH_FIRST_READY");
    }
  };
""")
        for script in ("sweep.js", "actions.js"):
            out.write((NSH / "tests" / script).read_text()+"\n")
        out.write("\n})();\n")


def measure(proc, work, log, args, name):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP")
    qmp(proc, "qmp_capabilities")
    wait_for(proc, log, "NSH_FIRST_READY", time.monotonic()+args.timeout)
    text = log.read_text(errors="replace")
    page = json.loads(text.split("NSH_PAGE ")[1].splitlines()[0])
    if page["name"] != name or page["error"] or not page["loaded"]:
        raise RuntimeError(page)
    action = json.loads(text.rsplit("NSH_ACTION ", 1)[1].splitlines()[0])
    if action.get("drop"):
        raise ValueError("Drag not supported")
    sampler = nsh_ramfb.Sampler(proc, work, log, (1010,367,810,850))
    try:
        time.sleep(args.settle)
        x, y = 740+action["x"], 367+action["y"]
        if action.get("hover"):
            qmp(proc, "input-send-event", events=[
                {"type":"abs","data":{"axis":axis,"value":round(pos*32767/size)}}
                for axis,pos,size in (("x",x,2560),("y",y,1440))])
        else:
            click(proc, x, y)
        if action.get("hold"):
            for down in (True,False):
                qmp(proc, "input-send-event", events=[
                    {"type":"key", "data":{"down":down,"key":{"type":"qcode","data":action["hold"]}}}])
                time.sleep(.35)
        if action["keys"]:
            codes = {" ": "spc", "\n": "ret"}
            events = [{"type":"key", "data":{"down":down,"key":{"type":"qcode","data":codes.get(key,key)}}}
                      for key in action["keys"] for down in (True,False)]
            qmp(proc, "input-send-event", events=events)
        time.sleep(1)
    finally:
        summary = sampler.finish()
    text = log.read_text(errors="replace")
    error = serial_failure(text)
    if error or re.search("NSH_HIT |NSH_REDRAW |NSH_RESULT ",text.split("NSH_FIRST_READY",1)[1]):
        raise RuntimeError(error or "Active interaction probes")
    trigger = "move" if action.get("hover") else "key" if action.get("hold") or action.get("keys") else "left-"
    first = next(delay for kind, delay in summary["response_us"] if kind == trigger)
    return dict(action=action, ramfb=summary, trigger=trigger, first_us=first)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pages", nargs="+", required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=float, default=60)
    parser.add_argument("--settle", type=float, default=1)
    args = parser.parse_args()
    args.ramfb = True
    source = (NSH / "res/gallery/App.tsx").read_text()
    entries = re.findall(r'{ name: "([^"]+)", detail: .*screen: lazy\(\(\) => import\("\./([^"]+)"', source)
    numbers = {name:(n,module) for n,(name,module) in enumerate(entries,1)}
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=True)
    failures = 0
    with (args.output / "pages.jsonl").open("w") as out:
        for name in args.pages:
            number,module = numbers[name]
            log = args.output / f"{number:02}-{name}.log"
            log.write_text("")
            row = dict(name=name,error="")
            try:
                with tempfile.TemporaryDirectory() as tmp:
                    work = Path(tmp)
                    cmd = machine(image(work,lambda res:prepare(res,name,module)),log,args)
                    if args.hvf:
                        cmd[2] = cmd[2].replace("accel=tcg","accel=hvf")
                        cmd[4] = "host"
                    nsh_ramfb.configure(cmd,work,log,args)
                    with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
                        try:
                            row.update(measure(proc,work,log,args,name))
                        finally:
                            proc.terminate()
                            proc.wait(timeout=5)
                if row["first_us"] is None:
                    row["error"] = "No visible change in first trigger interval"
            except Exception as exc:
                row["error"] = repr(exc)
            failures += bool(row["error"])
            print(json.dumps(row),file=out,flush=True)
            print(name,row.get("first_us"),row["error"],flush=True)
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
