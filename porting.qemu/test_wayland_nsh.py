"""Exercise NSH TSX applications on the standalone Wayland desktop.

Use a 2560x1440 P4 image built with NSH=yes WAYLAND=yes. Pass --wlnsh to
test a separate client binary. Only the temporary rootfs is modified.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import PORT, W, H, click, qmp
from test_wayland_native import boot


def exercise(proc, work, unused, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    log = work / "serial.log"

    def wait(check, label):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and proc.poll() is None:
            text = log.read_text(errors="replace")
            if "NSH_WL_CLOSE status=1" in text or "abort!!" in text:
                break
            result = check(text)
            if result:
                return result
            time.sleep(.3)
        raise RuntimeError(f"Missing {label}")

    def key(*keys):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=k) for k in keys])
        time.sleep(.25)

    def checkpoint(name):
        qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")

    def region(left, top, width, height):
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        with path.open("rb") as f:
            if [f.readline().strip() for _ in range(3)] != [b"P6", b"2560 1440", b"255"]:
                raise RuntimeError("Expected 2560x1440 RGB guest display")
            base = f.tell()
            data = bytearray()
            for row in range(y + top, y + top + height):
                f.seek(base + ((row * W) + x + left) * 3)
                data += f.read(width * 3)
            return bytes(data)

    wait(lambda t: "EWWAYD_READY" in t and "xdev=absent" in t, "native session")
    for index, app, width in [(5, "gomoku", 840), (6, "activity", 960), (4, "gallery", 960)]:
        key(f"f{index+2}")
        window = wait(lambda t: re.search(
            rf"SHELL_WINDOW {index} 1 (\d+) (\d+) {width} 540", t), app)
        x, y = map(int, window.groups())
        if index == 5:
            # Move the pointer clear before checking the human and AI stones.
            click(proc, (x + 306, y + 271))
            wait(lambda _: region(290, 255, 32, 32).count(bytes.fromhex("2b3332")) > 60,
                 "black center stone")
            wait(lambda _: region(65, 38, 470, 470).count(bytes.fromhex("f7f5eb")) > 60,
                 "white reply")
        elif index == 6:
            click(proc, (x + 862, y + 27))
            # First glyph and its copy appear at different positions in the
            # search box. No caret, placeholder or changing process rows.
            def ink():
                return sum(a < 95 and b < 95 and c < 95 for a, b, c in
                           zip(*[iter(region(779, 18, 28, 18))] * 3))
            key("x")
            initial = wait(lambda _: ink(), "typed search")
            key("ctrl", "c")
            key("ctrl", "v")
            wait(lambda _: ink() > initial * 1.6, "paste into search")
        else:
            # Select a different demo. The sidebar selection and the pane's
            # breadcrumb must both change, independently of lazy demo loading.
            def selected():
                return region(172, 153, 30, 12).count(b"\xff\xff\xff") > 320
            first = region(275, 6, 190, 28)
            click(proc, (x + 63, y + 160))
            wait(lambda _: selected() and region(275, 6, 190, 28) != first,
                 "Gallery AI Chat selection")
        checkpoint(app)
        click(proc, (x + width - 12, y - 12))
        wait(lambda t: f"SHELL_WINDOW {index} 0" in t, app + " close")
        print("PASS", app, flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--wlnsh", type=Path,
                        help="Replace /apps/nsh/wlnsh only in the temporary image")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "staged")
        target = args.root / "apps/nsh/wlnsh"
        if args.wlnsh:
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(args.wlnsh, target)
        if not target.is_file():
            raise RuntimeError("Missing /apps/nsh/wlnsh, build NSH with WAYLAND=yes or pass --wlnsh")
        for name in ("nsh", "activity", "gomoku"):
            if not (args.root / "apps" / name / "res/App.tsx").is_file():
                raise RuntimeError(f"Missing {name} TSX resources")
        boot(args, work, exercise)
