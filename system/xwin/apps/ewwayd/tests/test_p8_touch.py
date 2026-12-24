"""End-to-end shell gestures at 200% on a rotated screen in a disposable VM."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import W, H, qmp
from test_wayland_native import boot
from test_p8_lock import set_password


def prepare(root):
    path = root / "etc/display.json"
    cfg = json.loads(path.read_text())
    assert (cfg["width"], cfg["height"]) == (W, H)
    cfg.update(wayland_scale=200, rotate=1, wayland_split=1, wayland_login=0)
    path.write_text(json.dumps(cfg))
    set_password(root, "qa8")
    w, h = H//2, W//2
    replay = bytearray()

    def tap(x, y, delay=300):
        # The native controller reports physical panel coordinates.
        for action, wait in ((1, delay), (3, 70)):
            replay.extend(struct.pack("<6H", 0x8000, 1, wait, 0x8000 | action << 8 | 3,
                                      W-1-2*y, 2*x))

    # Replay starts only once Notes has focus. Restore it before changing theme.
    tap(500, 416, 1050)
    tap(w//2-35, h-50, 1000)
    tap(94, 20)
    tap(278, 114)
    tap(278, 114)
    tap(330, 65)
    tap(w-304, 20)
    tap(w-290, 218, 1000)
    tap(w-100, 218, 900)
    # Tapping the Dock or the menu during the lock must have no effect.
    tap(w//2+35, h-50, 1000)
    tap(94, 20)
    cell = min(58, (w-24)//13)
    row = min(50, (h-158)//5)
    for i, j in [(0, 1), (0, 2), (8, 0), (11, 4)]:
        tap((w-13*cell)//2 + i*cell + cell//2, (h-5*row+132)//2 + j*row + row//2)
    (root / "etc/wayland-touch.bin").write_bytes(replay)


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    log = work / "serial.log"

    def wait(marker):
        while proc.poll() is None and time.monotonic() < deadline:
            data = log.read_text(errors="replace")
            if any(x in data for x in ("WL_LOCK_DENIED", "EWWAYD_REJECT", "WL_NATIVE_FAILED",
                                        "APP_READY calc", "SHELL_EXEC_FAIL", "EWWAYD_CLIENT_FAIL")):
                raise RuntimeError("Guest failed or an input reached the wrong surface")
            if marker in data:
                return data
            if "WL_TOUCH_REPLAY_END" in data:
                raise RuntimeError("Replay ended without " + marker)
            time.sleep(.05)
        raise TimeoutError(marker)

    def shot(name):
        time.sleep(.17)
        qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
        path = work / "screen.ppm"
        qmp(proc, "screendump", filename=str(path))
        rgb = path.read_bytes().split(b"\n", 3)[3]
        return rgb.count(bytes.fromhex("fff1cb"))

    wait("SHELL_READY 720x1280")
    qmp(proc, "send-key", keys=[dict(type="qcode", data="f2")])
    wait("APP_READY notes")
    if shot("initial") < 4000:
        raise RuntimeError("Notes did not appear")
    wait("SHELL_RESTORE 0")
    wait("SHELL_PIN 0 0")
    wait("SHELL_PIN 0 1")
    wait("SHELL_PANEL 1")
    shot("controls")
    wait("SHELL_DARK 1")
    shot("dark")
    wait("WL_LOCKED")
    if shot("locked") > 1000:
        raise RuntimeError("Notes leaked through the lock screen")
    wait("WL_UNLOCKED")
    if shot("restored") < 4000:
        raise RuntimeError("Notes missing after unlock")
    data = wait("WL_TOUCH_REPLAY_END")
    if data.count("APP_READY notes") != 1 or "SHELL_MENU 1" in data.split("WL_LOCKED", 1)[1]:
        raise RuntimeError("Unexpected window or menu activation")
    print("PASS 200% portrait touch, restore, unpin, pin, theme, lock isolation, unlock")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=50)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    if b"WL_TOUCH_REPLAY_END" not in (args.root / "apps/ewwayd/ewwayd").read_bytes():
        parser.error("Use a compositor built with EW_P7_INJECT=yes")
    with tempfile.TemporaryDirectory() as name:
        work = Path(name)
        args.root = shutil.copytree(args.root, work / "root")
        prepare(args.root)
        boot(args, work, exercise)
