"""Native QEMU display/compatibility tests; build EW_P7_INJECT=yes EW_P5_TRACE=yes."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import time

from p5_report import parse

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import button, qmp
from test_wayland_native import boot


def exercise(args, work, percent, rotation):
    config = args.root / "etc/display.json"
    cfg = json.loads(config.read_text())
    cfg.update(wayland_scale=percent, rotate=rotation, wayland_split=2)
    config.write_text(json.dumps(cfg))
    pw, ph = cfg["width"], cfg["height"]
    ow, oh = (ph, pw) if rotation % 2 else (pw, ph)
    w, h = ((p-1)*100//percent+1 for p in (ow, oh))
    x, y = w//2-278, h//2-226

    def boundary(v):
        return (v*percent+99)//100

    def physical(u, v):
        return ((u, v), (pw-1-v, u), (pw-1-u, ph-1-v), (v, ph-1-u))[rotation]

    def sample(data, u, v):
        a, b = physical(u, v)
        start = (b*pw+a)*3
        return data[start:start+3]

    # A cancelled first digit and a staggered two-contact gesture must
    # contribute no button events. Only the last, single tap enters "1".
    replay = args.root / "etc/wayland-touch.bin"
    with replay.open("wb") as stream:
        def frame(delay, *edges):
            stream.write(struct.pack("<HHH", 0x8000, len(edges), delay))
            for act, slot, dx in edges:
                a, b = physical(boundary(x+dx), boundary(y+300))
                stream.write(struct.pack("<HHH", 0x8000 | act << 8 | slot, a, b))

        frame(1200, (1, 3, 120))
        frame(80, (4, 3, 120))
        frame(80, (1, 5, 120))
        frame(80, (1, 9, 200), (2, 5, 140))
        frame(80, (3, 9, 200))
        frame(80, (3, 5, 140))
        frame(80, (1, 2, 45))
        frame(80, (3, 2, 45))

    def scenario(proc, temp, _, timeout):
        if "QMP" not in json.loads(proc.stdout.readline()):
            raise RuntimeError("Missing QMP greeting")
        qmp(proc, "qmp_capabilities")
        deadline = time.monotonic()+timeout
        serial = temp / "serial.log"
        path = temp / "frame.ppm"

        def grab():
            qmp(proc, "screendump", filename=str(path), format="ppm")
            magic, dims, depth, data = path.read_bytes().split(b"\n", 3)
            assert (magic, dims, depth) == (b"P6", f"{pw} {ph}".encode(), b"255")
            return data

        def wait(marker, check, frames=0):
            while time.monotonic() < deadline:
                time.sleep(.25)
                log = serial.read_text(errors="replace")
                if any(s in log for s in ("EWWAYD_CLIENT_FAIL", "EWWAYD_REJECT", "WL_NATIVE_FAILED")):
                    raise RuntimeError("Guest error")
                if marker in log:
                    if frames:
                        # Input replay completion is not a presentation fence.
                        # Wait for the guest to flush the resulting snapshot.
                        done = parse(log, "display")[1]
                        if sum(f["area"] == 320*428 and not f["result"] for f in done) < frames:
                            continue
                    data = grab()
                    if check(data):
                        return data
            raise TimeoutError(marker)

        def key(code):
            qmp(proc, "send-key", keys=[dict(type="qcode", data=code)])
            time.sleep(.45)

        def click(u, v):
            a, b = physical(u, v)
            qmp(proc, "input-send-event", events=[
                dict(type="abs", data=dict(axis=axis, value=int((pos+.5)*32768/size)))
                for axis, pos, size in (("x", a, pw), ("y", b, ph))])
            time.sleep(.25)
            button(proc, True)
            button(proc, False)

        def display(data):
            return b"".join(sample(data, boundary(x+i), boundary(y+j))
                            for j in range(40, 96) for i in range(185, 310))

        wait(f"SHELL_READY {w}x{h}", lambda d: sample(d, 0, 0).hex() == "152539")
        key("f3")
        entered = wait("WL_TOUCH_REPLAY_END", lambda d:
                       sample(d, boundary(x), boundary(y+100)).hex() == "182840" and
                       sample(d, boundary(x)-1, boundary(y+100)).hex() != "182840", 1)
        # Compare to independently typed text after clearing the calculator.
        first = display(entered)
        key("esc")
        empty = wait("APP_READY calc", lambda d: display(d) != first, 2)
        key("1")
        wait("APP_READY calc", lambda d: display(d) == first and display(d) != display(empty), 3)
        log = serial.read_text(errors="replace")
        assert "APP_ENTER 0" in log and "APP_ENTER 1" in log
        frames = parse(log, "scale")[1]
        partial = [f for f in frames if f["area"] == 320*428 and not f["result"]]
        expected = (boundary(x+320)-boundary(x))*(boundary(y+428)-boundary(y))
        assert len(partial) >= 3 and all(f["output_px"] == expected for f in partial), partial
        click(boundary(x+308), boundary(y-12))
        wait("WL_CLOSE 1", lambda d: sample(d, boundary(x+100), boundary(y+100)).hex() != "182840")
        click(0, 0)
        wait("SHELL_MENU 1", lambda d: sample(d, boundary(230), boundary(118)).hex() == "f7f9fc")
        click(ow-1, oh-1)
        wait("SHELL_MENU 1", lambda d: sample(d, boundary(230), boundary(118)).hex() != "f7f9fc")
        print(f"PASS scale={percent} rotate={rotation} logical={w}x{h} pixels={expected}"
              " split, edges, pointer-only tap, cancel, multi-touch suppression, dirty scanout")

    boot(args, work, scenario)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--server", type=Path, help="Optional test-only compositor")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=100)
    args = parser.parse_args()
    base, output = args.root, args.output
    for percent, rotation in ((150, 0), (200, 1)):
        with tempfile.TemporaryDirectory() as name:
            work = Path(name)
            args.root = shutil.copytree(base, work / "root")
            exe = args.root / "apps/ewwayd/ewwayd"
            if args.server:
                shutil.copy2(args.server, exe)
            if not all(s in exe.read_bytes() for s in (b"WL_TOUCH_REPLAY_END", b"P5_FRAME")):
                parser.error("Test requires EW_P7_INJECT=yes EW_P5_TRACE=yes")
            args.output = output / str(percent) if output else None
            exercise(args, work, percent, rotation)
