"""Long-running display standby trial on a disposable AArch64 guest."""
import argparse
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

from test_desktop import click, qmp
from test_wayland_native import PORT, boot
sys.path.insert(0, str(PORT.parent / "system/xwin/apps/ewwayd/tests"))
from test_p9_apps import instrument, EMPTY


def trial(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    log = (work / "serial.log").open(errors="replace")
    frame = work / "frame.ppm"
    events = ""

    def poll():
        nonlocal events
        events += log.read()
        if proc.poll() is not None or re.search(
                r"panic|EWWAYD_(REJECT|OUTPUT_FAILED|CONNECTION_LIMIT)|SHELL_(EXEC|FORK)_FAIL|"
                r"WL_(NATIVE|STANDBY)_FAILED|EWWAYD_CLIENT_FAIL", events):
            raise RuntimeError(events[-1200:])

    def wait(marker):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            poll()
            if marker in events:
                return
            time.sleep(.04)
        raise TimeoutError(marker)

    def key(*names):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=k) for k in names], **{"hold-time": 60})
        time.sleep(.18)

    def capture(check):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            poll()
            qmp(proc, "screendump", filename=str(frame), format="ppm")
            magic, dims, maximum, data = frame.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum, len(data)) != (b"P6", b"2560 1440", b"255", 2560*1440*3):
                raise ValueError("Expected 2560x1440 RGB")
            if check(data):
                return data
            time.sleep(.12)
        raise TimeoutError("Screen comparison")

    wait("SHELL_READY 2560x1440")
    began = time.monotonic()
    cycle = 0
    while cycle < args.cycles or time.monotonic()-began < args.hours*3600:
        cycle += 1
        events = ""
        key("f2")
        wait("SHELL_WINDOW 0 1 ")
        x, y, w, h = map(int, re.search(r"SHELL_WINDOW 0 1 (\d+) (\d+) (\d+) (\d+)", events).groups())

        def notes(rgb):
            return b"".join(rgb[(i*2560+x)*3:(i*2560+x+w)*3] for i in range(y, y+h))

        click(proc, (94, 20))
        wait("SHELL_MENU 1")
        click(proc, (262, 490))
        wait("SHELL_PAGE 2")
        click(proc, (128, 384))
        wait("SHELL_WINDOW 12 1 ")
        key("alt", "tab")
        grey = bytes.fromhex("8793a0")
        empty = notes(capture(lambda d: grey in notes(d)))
        key("a")
        typed = notes(capture(lambda d: notes(d).count(grey) < empty.count(grey)))
        if cycle % 2:
            key("ctrl", "alt", "s")
        else:
            click(proc, (2220, 18))
            wait("SHELL_PANEL 1")
            click(proc, (2470, 268))
        wait("WL_STANDBY heads=")
        capture(lambda d: d.count(0) == len(d))
        key("b")  # consumed by wake, must not modify the retained document
        wait("WL_RESUMED heads=")
        capture(lambda d: notes(d) == typed)
        key("alt", "tab")
        key("ctrl", "alt", "f12")
        wait("P9_DISCONNECT app=12 ")
        wait("DAILY_EXIT calendar 1")
        click(proc, (x+w-12, y-12))
        wait("SHELL_WINDOW 0 0 ")
        key("ctrl", "alt", "f11")
        wait(EMPTY)
        if any(events.count(f"SHELL_WINDOW {i} 1 ") != 1 for i in (0, 12)):
            raise RuntimeError("Unexpected duplicate or missing window")
        ms = int(re.search(r"WL_RESUMED heads=\d+ ms=(\d+)", events).group(1))
        heap, shm = map(int, re.search(r"P10_MEMORY heap=(\d+) shm=(\d+)", events).groups())
        if cycle == 1:
            baseline = heap+shm
        growth = heap+shm-baseline
        sample = dict(cycle=cycle, elapsed_s=round(time.monotonic()-began, 3),
                      resume_ms=ms, heap=heap, shm=shm, growth=growth, usage=EMPTY)
        with (args.output / "cycles.jsonl").open("a") as out:
            print(json.dumps(sample), file=out)
        if growth > args.max_growth_mib*1024*1024:
            raise RuntimeError("Compositor heap + shm growth exceeded limit")
        print("PASS", sample, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--sdk", type=Path, default=PORT.parent / "system/build_aarch64/virt")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=25)
    parser.add_argument("--cycles", type=int, default=2)
    parser.add_argument("--max-growth-mib", type=int, default=16)
    parser.add_argument("--hours", type=float, default=0)
    args = parser.parse_args()
    if args.max_growth_mib < 0 or args.cycles < 1 or args.timeout < 1 or not 0 <= args.hours < float("inf"):
        parser.error("Invalid trial duration")
    if not (args.root / "apps/daily/daily").is_file():
        parser.error("Expected Wayland root with P9 daily installed")
    args.output.mkdir(parents=True, exist_ok=True)
    (args.output / "cycles.jsonl").write_text("")
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        args.root = shutil.copytree(args.root, work / "root")
        shutil.copy2(instrument(args.sdk.resolve(), work), args.root / "apps/ewwayd/ewwayd")
        try:
            boot(args, work, trial)
        except Exception as exc:
            with (args.output / "cycles.jsonl").open("a") as out:
                print(json.dumps(dict(failure=type(exc).__name__, detail=str(exc))), file=out)
            raise
