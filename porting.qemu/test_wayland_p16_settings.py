"""Use the P15 launcher and real Settings buttons on a private P16 guest disk."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import click, qmp
from test_wayland_native import PORT, boot


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"

    def log():
        data = serial.read_text(errors="replace")
        if proc.poll() is not None or re.search(
                r"panic|P11_FALLBACK|P15_(FAIL|RESTART|INVALID)|SHELL_EXEC_FAIL|EWWAYD_REJECT|NSH_WL_DISCONNECT|Error:", data):
            raise RuntimeError("Unexpected failure or fallback")
        return data

    def wait(pattern, start=0):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            match = re.search(pattern, log()[start:])
            if match:
                return match
            time.sleep(.08)
        raise TimeoutError(pattern)

    def key(*codes):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=c) for c in codes],
            **{"hold-time": 75})
        time.sleep(.22)

    def capture(name):
        time.sleep(.5)
        qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")

    wait("SHELL_READY 2560x1440")
    wait("WL_DPI scale=200 font=100 touch=1")
    wait("P15_READY modules=255 ")
    time.sleep(.5)
    key("alt", "spc")
    wait(r"P15_FRAME epoch=\d+ overlay=8 ")
    for char in "settings":
        key(char)
    key("ret")
    wait("P11_READY key=settings ")
    baseline = int(wait(r"P16_APP key=settings id=([04]) preview=0 ").group(1))
    x, y, w = map(int, wait(r"SHELL_WINDOW 9 1 (\d+) (\d+) (\d+) ").groups())

    # P17 defaults to smart tiling. The launch coordinates above precede
    # the first resize, so wait for the committed tile before tapping.
    if re.search(r"P14_PREFS spaces=\d+ modes=[123],", log()):
        x, y, w = map(int, wait(r"P14_COMMIT app=10 x=(\d+) y=(\d+) w=(\d+) ").groups())

    def tap(a, b):
        start = len(log())
        click(proc, (x + 2*a, y + 2*b))
        return start

    def action(a, b, op, arg, active, preview, name):
        start = tap(a, b)
        wait(f"P16_SETTINGS {op} id={arg} ok=1", start)
        if active is not None:
            wait(f"P16_APP key=settings id={active} preview={preview} ", start)
        capture(name)

    capture("settings")
    sidebar = 228 if w//2 >= 768 else 0
    if not sidebar:
        tap(104, 90)
    capture("themes")
    width = w//2 - sidebar
    pad = 8 if width < 360 else 16
    columns = max(1, min(5, (width-24)//178))
    cell = (width-2*pad+10)//columns
    def swatch(index):
        return sidebar+pad+cell*(index%columns)+cell//2, pad+96+90*(index//columns)
    apply, cancel, reload_x = (42, 132, 222) if width >= 520 else (34, 111, 191)
    right = w//2-pad
    action(*swatch(2), "preview", 2, 2, 1, "dark-preview")
    action(right-cancel, 34, "cancel", 0, baseline, 0, "cancel")
    action(*swatch(1), "preview", 1, 1, 1, "endor-preview")
    action(right-apply, 34, "apply", 1, 1, 0, "endor-saved")
    action(right-reload_x, 34, "reload", 0, None, None, "reload")
    if log().count("P11_START key=settings\n") != 1:
        raise RuntimeError("Settings process restarted")
    print("PASS Settings theme preview, cancel, apply and reload in one live NSH window")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    p.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    p.add_argument("--hvf", action="store_true")
    p.add_argument("--output", type=Path, required=True)
    p.add_argument("--timeout", type=int, default=30)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
