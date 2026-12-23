"""Exercise the seven launchers and two auxiliary NSH windows on a private VM."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import click, pixel, qmp
from test_wayland_native import PORT, boot


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    deadline = time.monotonic() + timeout

    def log():
        data = serial.read_text(errors="replace")
        if proc.poll() is not None or any(marker in data for marker in (
                "SHELL_FORK_FAIL", "SHELL_EXEC_FAIL", "EWWAYD_REJECT", "NSH_WL_DISCONNECT",
                "NSH_WL_CLOSE status=", "EWWL_PALETTE_FAIL", "EWWAYD_CLIENT_FAIL", "event=limit")):
            raise RuntimeError("Guest or application failure")
        return data

    def wait(marker, count=1):
        while time.monotonic() < deadline:
            data = log()
            if data.count(marker) >= count:
                return data
            time.sleep(.05)
        raise TimeoutError(f"Missing {marker} occurrence {count}")

    wait("SHELL_READY 2560x1440")
    for app in (0, 1, 3, 4, 5, 6, 2):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": f"f{app+2}"}], **{"hold-time": 60})
        wait(f"SHELL_WINDOW {app} 1 ")
        time.sleep(.25)
    data = wait("NSH_WL_READY 0 ", 4)
    x, y = map(int, re.search(r"SHELL_WINDOW 2 1 (\d+) (\d+)", data).groups())
    point = x + 24, y + 24
    start = len(data)

    def check(name, color, at=point):
        image = work / "frame.ppm"
        until = min(deadline, time.monotonic() + 10)
        while time.monotonic() < until:
            log()
            qmp(proc, "screendump", filename=str(image))
            rgb = image.read_bytes().split(b"\n", 3)[3]
            if pixel(rgb, *at) == bytes.fromhex(color):
                qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")
                return
            time.sleep(.15)
        raise RuntimeError("Unexpected main window color at " + name)

    check("seven", "0969da")
    for cycle in range(1, 4):
        click(proc, point)
        wait("NSH_WL_READY 1 220x130", cycle)
        wait("NSH_WL_READY 2 210x120", cycle)
        check(f"open-{cycle}", "5655ac")
        if cycle == 1:
            click(proc, (300, 20))
            check("overview", "122138", (5, 5))
            qmp(proc, "send-key", keys=[{"type": "qcode", "data": "esc"}])
            check("resumed", "5655ac")
        click(proc, point)
        for child in (1, 2):
            wait(f"NSH_WL_CLOSED {child}\n", cycle)
        check(f"closed-{cycle}", "0969da")
    data = log()
    for app in range(7):
        if data.count(f"SHELL_LAUNCH {app}\n") != 1 or f"SHELL_WINDOW {app} 0 " in data:
            raise RuntimeError(f"Unexpected application exit or duplicate launch for {app}")
    if "P5_RESOURCE" in data:
        if "event=accept " in data[start:] or "event=drop " in data[start:]:
            raise RuntimeError("Auxiliary windows changed the number of connections")
        print("PASS no additional connections during auxiliary window lifecycle")
    print("PASS seven simultaneous apps, two children opened and closed three times")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=180)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "staged")
        shutil.copy2(PORT.parent / "system/xwin/apps/nsh/tests/p6-windows.tsx",
                     args.root / "apps/nsh/res/App.tsx")
        boot(args, work, exercise)
