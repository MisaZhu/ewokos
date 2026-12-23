"""P8 shell interactions against an unmodified disposable Wayland image copy."""
import argparse
from functools import partial
import json
from pathlib import Path
import re
import shutil
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"


def exercise(proc, work, _, timeout, *, sound=False):
    from test_desktop import qmp, pixel, click, W, H
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    note = W // 2 - 35
    path = work / "panel.ppm"

    def log():
        text = (work / "serial.log").read_text(errors="replace")
        if any(s in text for s in ("EWWAYD_REJECT", "SHELL_EXEC_FAIL", "SHELL_FORK_FAIL",
                                   "EWWAYD_CLIENT_FAIL", "SESSION_FAIL", "WL_NATIVE_FAILED")):
            raise RuntimeError("Guest failure")
        return text

    def wait(marker, count=1):
        while time.monotonic() < deadline and proc.poll() is None:
            if log().count(marker) >= count:
                return
            time.sleep(.1)
        raise TimeoutError(marker)

    def check(name, x=None, y=None, color=None, *, volume=None):
        end = min(deadline, time.monotonic()+8)
        while time.monotonic() < end:
            log()
            qmp(proc, "screendump", filename=str(path), format="ppm")
            magic, dims, maximum, rgb = path.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum) != (b"P6", f"{W} {H}".encode(), b"255"):
                raise RuntimeError("Expected 2560x1440 display")
            if volume is not None:
                # The center scanline of the 193-pixel level bar reflects
                # the worker's readback, including unavailable/zero states.
                samples = [pixel(rgb, W-364+i, 344) for i in range(193)]
                filled = samples.count(bytes.fromhex("218d8e"))
                ok = abs(filled - 193*volume//100) <= 2 and all(
                    v == bytes.fromhex("e5edf7") for v in samples[193*volume//100+2:-3])
            else:
                ok = pixel(rgb, x, y) == bytes.fromhex(color)
            if ok:
                qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
                return
            time.sleep(.2)
        raise TimeoutError(name)

    wait(f"SHELL_READY {W}x{H}")
    wait("EWWAYD_READY")
    click(proc, (W-304, 20))
    wait("SHELL_PANEL 1")
    check("controls", W-84, 90, "f7f9fc")
    if sound:
        check("volume-full", volume=100)
        click(proc, (W-125, 330))
        check("volume-lowered", volume=90)
        click(proc, (W-57, 330))
        check("volume-restored", volume=100)
        print("PASS virtio-snd volume readback 100% -> 90% -> 100%", flush=True)
    click(proc, (W-290, 218))
    wait("SHELL_DARK 1")
    check("dark", W-84, 90, "1d2c40")
    click(proc, (W-200, 280))
    wait("SHELL_HISTORY ")
    check("history", W-330, 438, "225da9")
    click(proc, (W-304, 20))
    wait("SHELL_PANEL 0")
    click(proc, (94, 20))
    wait("SHELL_MENU 1")
    check("pinned", 264, 98, "225da9")
    click(proc, (278, 114))
    wait("SHELL_PIN 0 0")
    check("unpinned", 264, 98, "30435b")
    click(proc, (128, 114))
    wait("SHELL_WINDOW 0 1 ")
    x, y, w, _ = map(int, re.search(r"SHELL_WINDOW 0 1 (\d+) (\d+) (\d+) (\d+)", log()).groups())
    check("running", note, H-24, "246bd3")
    click(proc, (x+w-60, y-12))
    check("minimized", note-5, H-24, "cb721b")
    click(proc, (note, H-50))
    wait("SHELL_RESTORE 0")
    check("restored", note, H-24, "246bd3")
    click(proc, (x+w-12, y-12))
    wait("SHELL_WINDOW 0 0 ")
    click(proc, (94, 20))
    wait("SHELL_MENU 1", 2)
    check("recent", 520, 110, "1d2c40")
    click(proc, (278, 114))
    wait("SHELL_PIN 0 1")
    click(proc, (394, 114))
    wait("SHELL_RECENT 0")
    wait("SHELL_WINDOW 0 1 ", 2)
    check("reopened", note, H-24, "246bd3")
    if log().count("SHELL_LAUNCH 0\n") != 2:
        raise RuntimeError("Unexpected Notes instance count")
    # Force non-default preferences for both fields and restart only this
    # disposable VM, preserving its private disk. History is session-local.
    click(proc, (94, 20))
    wait("SHELL_MENU 1", 3)
    click(proc, (278, 114))
    wait("SHELL_PIN 0 0", 2)
    wait("SHELL_PREFS_SAVED", 4)
    time.sleep(1)
    qmp(proc, "system_reset")
    wait("SHELL_PREFS_LOADED")
    wait("EWWAYD_READY", 2)
    click(proc, (94, 20))
    wait("SHELL_MENU 1", 4)
    check("persisted-theme", 230, 118, "1d2c40")
    check("persisted-pin", 264, 98, "30435b")
    print("PASS P8 control center, theme, history, pin, running, restore, recent and restart")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT)
    source = parser.add_mutually_exclusive_group()
    source.add_argument("--server", type=Path)
    source.add_argument("--image", type=Path, help="Published image in a temporary QEMU snapshot")
    parser.add_argument("--kernel", type=Path)
    parser.add_argument("--sound", action="store_true", help="Verify volume with silent virtio-snd")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=90)
    args = parser.parse_args()
    sys.path.insert(0, str(args.port.resolve()))
    from test_wayland_native import boot
    scenario = partial(exercise, sound=args.sound)
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.kernel = args.kernel or args.port / "kernel/kernel8.img"
        if args.image:
            from test_wayland_native import boot_image
            boot_image(args, work, scenario, args.image)
            return
        args.root = shutil.copytree(args.port / "system/build_aarch64_wayland", work / "root")
        if args.server:
            shutil.copy2(args.server, args.root / "apps/ewwayd/ewwayd")
        boot(args, work, scenario)


if __name__ == "__main__":
    main()
