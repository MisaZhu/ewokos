"""Boot each Gallery page in QEMU, recording one frame per demo.

Run with --output DIR. Use --start 1 --count 25 or --pages Switch Plot for
smaller batches. The test driver only exists in a disposable guest copy.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
import math
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, click, capture, image, machine, qmp

NSH = PORT.parent / "system/xwin/apps/nsh"


def serial_failure(text):
    # A lazy page can succeed initially and throw on a later timer repaint.
    # Search the entire boot, including diagnostics emitted during capture.
    for line in text.splitlines():
        if re.search(r"NSH_UNAVAILABLE|abort!!|login:|kernel panic|segmentation fault|"
                     r"nsh: (?:[A-Za-z]*Error:|QuickJS exception|too many pending jobs|"
                     r"uncaught exception|cannot open )", line, re.IGNORECASE):
            return line.strip()[:240]
    return ""


def run(args):
    source = (NSH / "res/gallery/App.tsx").read_text()
    entries = re.findall(r'{ name: "([^"]+)", detail: .*screen: lazy\(\(\) => import\("\./([^"]+)"', source)
    if len(entries) != source.count("screen: lazy(") or len(entries) != 75:
        raise RuntimeError("Unexpected Gallery manifest")
    if args.pages:
        pages = [(name, dict(entries)[name]) for name in args.pages]
    else:
        pages = entries[args.start-1:args.start-1+args.count]
    if not pages:
        raise ValueError("No pages selected")

    args.output.mkdir(parents=True, exist_ok=True)
    failed, seen = [], set()
    with ThreadPoolExecutor(max_workers=args.jobs) as pool, (args.output / "pages.jsonl").open("w") as out:
        futures = {pool.submit(boot, args, entries.index(entry)+1, *entry): entry for entry in pages}
        for future in as_completed(futures):
            name, module = futures[future]
            try:
                record = future.result()
                if record["sha256"] in seen:
                    record["error"] = record["error"] or "duplicate body pixels"
                seen.add(record["sha256"])
            except Exception as exc:
                record = {"name":name, "module":module, "error":str(exc), "loaded":False}
            if record["error"] or not record["loaded"]:
                failed.append(name)
            print(json.dumps(record), file=out, flush=True)
            print(name, record["error"] or "OK", record.get("seconds"), flush=True)
    print(len(pages)-len(failed), "of", len(pages), "passed", failed)
    return int(bool(failed))


def interact(proc, log, record):
    def marker(prefix):
        text = log.read_text(errors="replace")
        if prefix not in text:
            return None
        line = text.rsplit(prefix, 1)[1].splitlines()[0]
        return json.loads(line)

    action = marker("NSH_ACTION ")
    record["action"] = action
    if not action or "x" not in action:
        record["error"] = "no visible action target"
        return
    if record["name"] == "WebView":
        end = time.monotonic()+6
        while "NSH_WEB_FRAME " not in log.read_text(errors="replace"):
            if time.monotonic() >= end:
                record["error"] = "no browser frame"
                return
            time.sleep(.15)
    def move(x,y):
        qmp(proc, "input-send-event", events=[
            {"type":"abs","data":{"axis":axis,"value":round(pos*32767/size)}}
            for axis,pos,size in (("x",740+x,2560), ("y",367+y,1440))])
        time.sleep(.16)
    if action.get("drop"):
        move(action["x"],action["y"])
        qmp(proc, "input-send-event", events=[{"type":"btn","data":{"button":"left","down":True}}])
        time.sleep(.3)
        for step in range(1,6):
            move(*(action[k]+(action["drop"][k]-action[k])*step/5 for k in ("x","y")))
        qmp(proc, "input-send-event", events=[{"type":"btn","data":{"button":"left","down":False}}])
    elif action.get("hover"):
        move(action["x"],action["y"])
    else:
        click(proc, 740+action["x"], 367+action["y"])
    if record["name"] == "Notifications":
        def notice(body):
            deadline = time.monotonic()+8
            while time.monotonic()<deadline:
                value = marker("NSH_NOTICE ")
                if value and body in value["body"]:
                    return value
                time.sleep(.12)
            raise RuntimeError("Missing xserverd notification: "+body)
        prompt = notice("Allow local notifications?")
        click(proc, prompt["x"], prompt["y"])
        click(proc, *action["Show"])
        first = notice("Are you coming tonight?")
        click(proc, *action["Remove"])
        deadline = time.monotonic()+8
        while "NSH_NOTICE_CLOSED "+first["id"] not in log.read_text(errors="replace"):
            if time.monotonic() > deadline:
                raise RuntimeError("Notification window was not closed")
            time.sleep(.12)
        click(proc, *action["Show"])
        first = notice("Are you coming tonight?")
        click(proc, *action["Replace"])
        updated = notice("I saved you a seat.")
        if first["id"]!=updated["id"] or (first["x"],first["y"])!=(updated["x"],updated["y"]):
            raise RuntimeError("Notification was not replaced in place")
        click(proc, updated["x"], updated["y"])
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
    end = time.monotonic()+3.5
    while time.monotonic() < end:
        if record["name"] == "Sound":
            match = re.search(action["expected"], log.read_text(errors="replace"))
            if match:
                frames, written, peak = map(int, match.groups())
                if written != frames*4 or not peak:
                    record["error"] = "silent or incomplete stereo PCM " + match.group()
                    return
            result = match and match.group()
        else:
            result = marker("NSH_RESULT ")
        if result:
            record["observed"] = result
            time.sleep(.4)
            return
        time.sleep(.15)
    record["error"] = "missing expected response"


def boot(args, number, name, module):
    start = time.monotonic()
    base = f"{number:02}-{name}"
    log = args.output / (base + ".log")
    log.write_text("")

    def prepare(res):
        for path in (NSH / "res").rglob("*"):
            if path.is_file() and path.read_bytes() != (res / path.relative_to(NSH / "res")).read_bytes():
                raise RuntimeError("Stale guest source " + str(path))
        with (res / "runtime.js").open("a") as out:
            out.write("\n;globalThis.sweepPage=" + json.dumps([name, module]) + ";\n")
            out.write((NSH / "tests/sweep.js").read_text())
            if args.interact:
                out.write((NSH / "tests/actions.js").read_text())

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        command = machine(image(work, prepare), log, args)
        if args.hvf:
            command[2] = command[2].replace("accel=tcg", "accel=hvf")
            command[4] = "host"
        with subprocess.Popen(command, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("No QMP greeting")
                qmp(proc, "qmp_capabilities")
                marker = "NSH_PAGE "
                while True:
                    text = log.read_text(errors="replace")
                    if marker in text and "\n" in text.split(marker, 1)[1]:
                        break
                    if proc.poll() is not None or "abort!!" in text or "login:" in text or time.monotonic()-start > args.timeout:
                        raise RuntimeError(f"Missing {name}, inspect {log}")
                    time.sleep(.15)
                record = json.loads(text.split(marker, 1)[1].splitlines()[0])
                if record["name"] != name:
                    raise RuntimeError(record)
                time.sleep(args.settle)
                if args.interact and not record["error"]:
                    interact(proc,log,record)
                filename = base + ".png"
                pixels = capture(proc, work, filename)
                (args.output / filename).write_bytes((work / filename).read_bytes())
                failure = serial_failure(log.read_text(errors="replace"))
                if failure:
                    record["error"] = record["error"] or failure
                if len(set(pixels)) < 5:
                    record["error"] = record["error"] or "blank pixels"
                record.update(image=filename, sha256=hashlib.sha256(pixels).hexdigest(), module=module,
                              seconds=round(time.monotonic()-start, 2))
                return record
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--pages", nargs="+")
    parser.add_argument("--start", type=int, default=1)
    parser.add_argument("--count", type=int, default=75)
    parser.add_argument("--interact", action="store_true")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--jobs", type=int, default=1)
    parser.add_argument("--settle", type=float, default=1.0,
                        help="Seconds to observe after the first page marker before capture (default 1)")
    args = parser.parse_args()
    if not math.isfinite(args.settle) or args.settle < 0:
        parser.error("--settle must be finite and nonnegative")
    raise SystemExit(run(args))
