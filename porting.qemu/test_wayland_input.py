"""P7 NSH controlled field, UTF-8 and touch validation in a private VM."""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import tempfile
import time
from test_desktop import PORT, W, qmp, click
from test_wayland_native import boot


def replay():
    # The first native 480x540 window is at 922,438 on a fresh 2560x1440 desktop.
    def frame(delay, *records):
        return struct.pack("<HHH", 0x8000, len(records), delay) + b"".join(
            struct.pack("<HHH", 0x8000 | act << 8 | i, x+922, y+438) for act, i, x, y in records)
    return b"".join([
        frame(1400, (1, 2, 120, 190)), frame(70, (3, 2, 120, 190)),
        frame(250, (1, 6, 120, 190)), frame(100, (4, 6, 120, 190)),
        frame(300, (1, 8, 120, 190)), frame(900, (3, 8, 120, 190)),
        frame(300, (1, 1, 110, 400), (1, 4, 280, 400)),
        frame(150, (2, 1, 70, 350), (2, 4, 320, 350)),
        frame(100, (3, 1, 70, 350), (3, 4, 320, 350)),
    ])


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    log = work / "serial.log"

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and proc.poll() is None:
            data = log.read_text(errors="replace")
            found = re.search(pattern, data)
            if found:
                return found
            if "NSH_WL_CLOSE" in data or "EWWAYD_REJECT" in data:
                break
            time.sleep(.2)
        raise RuntimeError(pattern)

    def key(*codes):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": code} for code in codes])
        time.sleep(.35)

    def color(y, expected):
        image = work / "snapshot.ppm"
        until = time.monotonic()+12
        while time.monotonic() < until:
            qmp(proc, "screendump", filename=str(image), format="ppm")
            rgb = image.read_bytes().split(b"\n", 3)[3]
            pos = ((top+y)*W+left+85)*3
            actual = rgb[pos:pos+3].hex()
            if actual == expected:
                return
            time.sleep(.2)
        raise RuntimeError(f"row {y}: {actual} != {expected}")

    wait("EWWAYD_READY")
    if args.probe:
        key("f5")
        wait("P7_PASTE_OK")
        if args.touch:
            wait("WL_TOUCH_REPLAY_END")
        key("esc")
        wait("P7_INPUT_OK")
        if args.touch:
            wait("P7_CONTACTS_OK")
        print("PASS libewwl editor generation and UTF-8 clipboard")
        return
    key("f4")
    left, top = map(int, wait(r"SHELL_WINDOW 2 1 (\d+) (\d+) 480 540").groups())
    wait("NSH_WL_READY 0")
    if args.touch:
        wait("WL_TOUCH_REPLAY_END")
        color(180, "45a790")
        color(252, "9b18c4")
        print("PASS NSH single tap, cancel, long press, two-finger scroll and pinch")
    click(proc, (left+40, top+28))
    key("ctrl", "a")
    color(127, "7137cc")
    key("ctrl", "c")
    click(proc, (left+40, top+84))
    key("ctrl", "v")
    color(150, "0ba569")
    key("backspace")
    color(150, "a37722")
    key("ctrl", "a")
    key("x")
    color(150, "1155ac")
    if args.notes:
        key("f2")
        x, y = map(int, wait(r"SHELL_WINDOW 0 1 (\d+) (\d+) 560 400").groups())
        wait("APP_READY notes")
        key("ctrl", "v")
        wait("APP_PASTE notes")
        image = work / "notes.ppm"
        deadline = time.monotonic()+12
        while time.monotonic() < deadline:
            qmp(proc, "screendump", filename=str(image), format="ppm")
            rgb = image.read_bytes().split(b"\n", 3)[3]
            yellow = sum(rgb[((y+r)*W+x+20)*3:((y+r)*W+x+160)*3].count(
                bytes.fromhex("ffbd42")) for r in range(70, 100))
            if yellow > 120:
                break
            time.sleep(.2)
        else:
            raise RuntimeError("Missing smile in Notes")
        key("ctrl", "a")
        key("ctrl", "c")
        key("f4")
        time.sleep(.5)
        click(proc, (left+40, top+84))
        key("ctrl", "a")
        key("ctrl", "v")
        color(150, "0ba569")
        print("PASS Notes smile pixels and UTF-8 clipboard round trip")
    print("PASS controlled Aé中🙂 selection, copy, paste, scalar deletion and single ASCII commit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--wlnsh", type=Path)
    parser.add_argument("--probe", type=Path, help="Use the libewwl input_test executable")
    parser.add_argument("--notes", action="store_true", help="Also verify cross-app clipboard and smile")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--touch", action="store_true", help="Requires an EW_P7_INJECT=yes image")
    parser.add_argument("--timeout", type=int, default=40)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "root")
        nsh = args.root / "apps/nsh"
        if args.probe:
            shutil.copy2(args.probe, args.root / "apps/palette/palette")
        if args.wlnsh:
            shutil.copy2(args.wlnsh, nsh / "wlnsh")
        shutil.copy2(PORT.parent / "system/xwin/apps/nsh/tests/p7-input.tsx", nsh / "res/App.tsx")
        if args.touch:
            (args.root / "etc/wayland-touch.bin").write_bytes(replay())
        boot(args, work, exercise)
