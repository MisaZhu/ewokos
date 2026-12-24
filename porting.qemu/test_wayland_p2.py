"""Two Wayland processes in one XWin host. Run after building WAYLAND=yes.

Latency is wall time from QMP button-down injection to the first matching
screendump, including emulator and readback overhead, not display scanout.
"""

import argparse
import json
import math
from pathlib import Path
import re
import resource
import shutil
import subprocess
import sys
import tempfile
import time

from test_wayland import MARKERS, PORT, desktop, prepare


def idle_stats(pid):
    """CPU-time deltas for the QEMU process, not guest process utilisation."""
    def snapshot():
        text = subprocess.check_output(["ps", "-p", str(pid), "-o", "time="],
                                       stderr=subprocess.DEVNULL, text=True).strip()
        seconds = 0.0
        for field in text.split(":"):
            seconds = seconds * 60 + float(field)
        return time.monotonic(), seconds

    try:
        t0, cpu0 = snapshot()
        time.sleep(3)
        t1, cpu1 = snapshot()
    except (OSError, subprocess.CalledProcessError, ValueError) as exc:
        return {"idle_qemu_cpu_percent": None, "cpu_unavailable": str(exc)}
    return {"idle_qemu_cpu_percent": 100*(cpu1-cpu0)/(t1-t0), "idle_interval_s": t1-t0,
            "cpu_scope": "Host QEMU process CPU time, 100% per logical CPU, both windows idle"}


def run(proc, work, args):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    desktop.qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + args.timeout
    ppm = work / "frame.ppm"
    serial = work / "serial.log"

    def log():
        text = serial.read_text(errors="replace")
        if proc.poll() is not None or "wlshmtest: FAIL" in text or "EWWAYD_CLIENT_FAIL" in text:
            raise RuntimeError("guest failure")
        return text

    def wait(*markers):
        while time.monotonic() < deadline:
            data = log()
            missing = [m for m in markers if m not in data]
            if not missing:
                return
            time.sleep(.1)
        raise RuntimeError(f"Missing {markers}")

    def dump(name):
        desktop.qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")
        print(name, flush=True)

    captures = 0

    def frame(match, name=None):
        nonlocal captures
        while time.monotonic() < deadline:
            log()
            desktop.qmp(proc, "screendump", filename=str(ppm), format="ppm")
            captures += 1
            magic, dims, maximum, rgb = ppm.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum) != (b"P6", b"2560 1440", b"255"):
                raise RuntimeError("Expected default 2560x1440 XWin display")
            if match(rgb):
                if name:
                    dump(name)
                return rgb
            time.sleep(.01)
        raise RuntimeError(f"Missing {name or 'stack transition'}")

    def key(code):
        desktop.qmp(proc, "send-key", keys=[{"type": "qcode", "data": code}])
        time.sleep(.3)

    def shift_hold():
        start = len(log())
        for code, down in (("shift", True), ("a", True), ("a", False), ("shift", False)):
            desktop.qmp(proc, "input-send-event", events=[
                {"type": "key", "data": {"down": down, "key": {"type": "qcode", "data": code}}}])
            time.sleep(1.1 if code == "a" and down else .3)
        events = log()[start:]
        keys = re.findall(r"WL_KEY 1 (\d+) ([01])", events)
        mods = re.findall(r"WL_MOD 1 (\d+)", events)
        if keys != [("42", "1"), ("30", "1"), ("30", "0"), ("42", "0")] or mods != ["1", "0"]:
            raise RuntimeError(f"Unexpected Shift+A transitions {keys} modifiers {mods}")
        print("PASS Shift+A hold", flush=True)

    wait(*MARKERS, "EWWAYD_FRAME_OK 1 320x200", "EWWAYD_FRAME_OK 2 320x200",
         "WL_KEYMAP 1", "WL_KEYMAP 2", "WL_FOCUS 2")
    cyan, yellow, pink, orange, purple = map(bytes.fromhex,
        ("18bad0", "fad254", "e34289", "f29d38", "9942ee"))
    # Top-left of A is not occluded by B. Discover the desktop offset even
    # when XWin server decorations change.
    data = frame(lambda d: cyan*128 in d and pink*128 in d, "overlap")
    y, x = divmod(data.index(cyan*128)//3, desktop.W)

    def pixel(d, u, v):
        return desktop.pixel(d, x+u, y+v)

    frame(lambda d: pixel(d, 260, 150) == pink and pixel(d, 475, 270) == orange,
          "front-b")
    report = idle_stats(proc.pid)
    samples = []
    capture_count = 0
    switches = 0
    for i in range(args.samples * 2):
        u, v, color = (70, 40, yellow) if i % 2 == 0 else (460, 155, pink)
        desktop.move(proc, x+u, y+v)
        before = captures
        switches += 1
        start = time.perf_counter()
        desktop.qmp(proc, "input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": True}}])
        frame(lambda d: pixel(d, 260, 150) == color)
        samples.append((time.perf_counter()-start)*1000)
        capture_count += captures - before
        desktop.button(proc, False)
        if i == 0:
            wait("WL_BLUR 2", "WL_BUTTON 1 272 1", "WL_BUTTON 1 272 0")
            dump("front-a")
            key("a")
            wait("WL_KEY 1 30 1", "WL_KEY 1 30 0")
            shift_hold()
    wait("WL_BUTTON 2 272 1", "WL_BUTTON 2 272 0")
    report.update({"qmp_to_screendump_ms": samples, "n": len(samples),
                   "switch_requests": switches, "observed_transitions": len(samples),
                   "unobserved_transitions": switches-len(samples),
                   "screendump_samples": capture_count,
                   "old_state_samples": capture_count-len(samples),
                   "measurement": "One switch at a time until its first matching host capture. "
                                  "Includes QMP and readback. A stale sample is not a dropped frame. "
                                  "Successful runs cannot exclude intermediate frame loss."})
    for q in (50, 99):
        report[f"p{q}_ms"] = sorted(samples)[math.ceil(len(samples)*q/100)-1]
    def drag(u, v, dx, dy):
        desktop.move(proc, x+u, y+v)
        desktop.button(proc, True)
        desktop.move(proc, x+u+dx, y+v+dy)
        desktop.button(proc, False)
        desktop.move(proc, x+590, y+350)

    # B subtracts (14,52,32,32) from its input region. The pixel stays pink
    # until A receives the click through B and comes to the foreground.
    start = len(log())
    desktop.click(proc, (x+230, y+172))
    frame(lambda d: pixel(d, 260, 150) == yellow, "input-region")
    if "WL_BUTTON 1 272 1" not in log()[start:]:
        raise RuntimeError("Missing click through B")
    start = len(log())
    drag(70, 40, 390, 115)
    events = re.findall(r"WL_BUTTON (\d+) 272 ([01])", log()[start:])
    if events != [("1", "1"), ("1", "0")]:
        raise RuntimeError(f"Lost implicit pointer grab {events}")
    print("PASS input region and implicit grab", flush=True)
    desktop.click(proc, (x+460, y+155))
    frame(lambda d: pixel(d, 260, 150) == pink, "restacked")

    # B starts at A + (200,104). Drag up and right. Then enlarge to 356x232.
    drag(389, 92, 32, -40)
    frame(lambda d: pixel(d, 214, 149) == yellow and pixel(d, 350, 74) == pink
          and pixel(d, 537, 238) == orange, "moved")
    drag(544, 256, 36, 32)
    frame(lambda d: pixel(d, 565, 280) == orange and pixel(d, 547, 268) == orange,
          "resized")
    sizes = re.findall(r"EWWAYD_FRAME_OK 2 (\d+)x(\d+)", log())
    if not any(abs(int(w)-356)<=3 and abs(int(h)-232)<=3 for w, h in sizes):
        raise RuntimeError(f"Missing resize confirmation {sizes}")
    key("esc")
    wait("WL_DISCONNECT 2", "EWWAYD_FRAME_OK 3 320x200", "WL_KEYMAP 3")
    frame(lambda d: pixel(d, 260, 150) == purple and pixel(d, 565, 280) != orange,
          "reconnected")
    desktop.click(proc, (x+508, y+92))
    wait("WL_CLOSE 3")
    frame(lambda d: pixel(d, 260, 150) == yellow, "closed")
    key("m")
    wait("WL_REMAP_OK")
    frame(lambda d: pixel(d, 260, 150) == yellow and pixel(d, 30, 50) == cyan,
          "remapped")
    print("PASS Wayland two-client desktop", flush=True)
    return report


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--timeout", type=int, default=150)
    parser.add_argument("--samples", type=int, default=5, help="pairs of focus switches")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    if args.samples < 1:
        parser.error("expected at least one pair")

    report = {}

    def scenario(proc, work, terminal, timeout):
        try:
            report.update(run(proc, work, args))
        except Exception:
            print((work / "serial.log").read_text(errors="replace")[-4000:])
            if proc.poll() is None:
                desktop.qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
            raise

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "rootfs")
        prepare(args.root, multi=True)
        desktop.run(args, work, scenario)
        # desktop.run waits for QEMU before returning. ru_maxrss is the largest
        # child high-water mark, not a sum or guest compositor attribution.
        rss = resource.getrusage(resource.RUSAGE_CHILDREN).ru_maxrss
        report["host_children_peak_rss_mib"] = rss / (1024**2 if sys.platform == "darwin" else 1024)
        report["rss_scope"] = "Host child process maximum including make, mke2fs and QEMU"
        print(json.dumps(report), flush=True)
        if args.output:
            (args.output / "latency.json").write_text(json.dumps(report, indent=2)+"\n")


if __name__ == "__main__":
    main()
