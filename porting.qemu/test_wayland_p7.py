"""Check rotated and scaled OSK input against Notes, clipboard and physical keys."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import PORT, boot


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    log = work / "serial.log"
    config = json.loads((work / "private/etc/display.json").read_text())
    scale, rotate = config["wayland_scale"], config["rotate"]

    def wait(pattern):
        while time.monotonic() < deadline and proc.poll() is None:
            data = log.read_text(errors="replace")
            if re.search("EWWAYD_REJECT|EWWAYD_CLIENT_FAIL|WL_NATIVE_FAILED|SHELL_EXEC_FAIL", data):
                raise RuntimeError("Guest failure")
            match = re.search(pattern, data)
            if match:
                return match
            time.sleep(.08)
        raise TimeoutError(pattern)

    def physical(x, y):
        x, y = int((x + .5) * scale / 100), int((y + .5) * scale / 100)
        return ((x, y), (W-1-y, x), (W-1-x, H-1-y), (y, H-1-x))[rotate]

    def tap(x, y):
        px, py = physical(x, y)
        qmp(proc, "input-send-event", events=[
            dict(type="abs", data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in (("x", px, W), ("y", py, H))])
        time.sleep(.08)
        for down in (True, False):
            qmp(proc, "input-send-event", events=[dict(type="btn", data=dict(button="left", down=down))])
            time.sleep(.12)

    def key(*codes):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=c) for c in codes], **{"hold-time": 70})
        time.sleep(.23)

    w, h = map(int, wait(r"SHELL_READY (\d+)x(\d+)").groups())
    expected = (H, W) if rotate % 2 else (W, H)
    if any(abs(dim * scale - actual * 100) >= scale for dim, actual in zip((w, h), expected)):
        raise RuntimeError(f"Unexpected logical dimensions {w}x{h}")
    tap(w//2-35, h-50)
    nx, ny = map(int, wait(r"SHELL_WINDOW 0 1 (\d+) (\d+)").groups())
    wait("APP_READY notes")

    def line(name):
        time.sleep(.18)
        wait("APP_READY notes")
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path))
        magic, dims, maximum, frame = path.read_bytes().split(b"\n", 3)
        if (magic, dims, maximum) != (b"P6", f"{W} {H}".encode(), b"255"):
            raise RuntimeError("Unexpected frame size")
        if name:
            qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
        points = (physical(x, y) for y in range(ny+65, ny+104) for x in range(nx+12, nx+240))
        return b"".join(frame[i:i+3] for px, py in points for i in [(py*W+px)*3])

    cell, row = min(72, (w-24)//10), min(52, (h-144)//5)
    left, top = w//2-5*cell, h-12-5*row

    def soft(i, j):
        tap(left + i*cell + cell//2, top + j*row + row//2)

    empty = line("notes")
    key("shift", "a")
    physical_a = line(None)
    key("backspace")
    if physical_a == empty or line(None) != empty:
        raise RuntimeError("Physical A did not commit exactly once")
    tap(w-65, 20)
    soft(0, 3)
    soft(0, 2)
    if line("soft-a") != physical_a:
        raise RuntimeError("Soft and physical A differ")
    soft(8, 3)
    accented = line(None)
    soft(0, 4)
    for i, j in [(1, 3), (5, 2), (8, 1), (6, 3), (4, 2)]:
        soft(i, j)
    wait("IME_MODE 1")
    line("preedit")
    tap(w//2-180, top-32)
    wait("IME_COMMIT")
    soft(0, 4)
    chinese = line(None)
    soft(9, 3)
    mixed = line("mixed")
    if len({empty, physical_a, accented, chinese, mixed}) != 5:
        raise RuntimeError("Missing visible UTF-8 input")
    key("ctrl", "c")
    wait("APP_COPY notes")
    for expected in (chinese, accented, physical_a, empty):
        key("backspace")
        if line(None) != expected:
            raise RuntimeError("Backspace did not remove exactly one code point")
    key("ctrl", "v")
    wait("APP_PASTE notes")
    if line("restored") != mixed:
        raise RuntimeError("Clipboard round trip changed text")
    print(f"PASS {scale}% rotation={rotate} {w}x{h} Notes, OSK, preedit, selection, deletion and paste")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--scale", type=int, choices=(100, 150, 200), default=150)
    parser.add_argument("--rotation", type=int, choices=range(4), default=0)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "private")
        path = args.root / "etc/display.json"
        path.write_text(json.dumps(dict(json.loads(path.read_text()),
                                       wayland_scale=args.scale, rotate=args.rotation)))
        boot(args, work, exercise)
