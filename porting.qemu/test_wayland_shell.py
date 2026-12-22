"""QEMU native shell: launcher, pinyin, calculator, clipboard, task switching."""
import argparse
import json
from pathlib import Path
import tempfile
import time

import test_desktop as desktop
from test_desktop import qmp, click, pixel, W, H, PORT


def scenario(proc, work, _terminal, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    serial = work / "serial.log"

    def key(*codes):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": c} for c in codes],
            **{"hold-time": 90})
        time.sleep(.32)

    def capture(name, marker, match):
        path = work / "frame.ppm"
        stop = min(deadline, time.monotonic() + (60 if name == "desktop" else 18))
        while time.monotonic() < stop:
            time.sleep(.22)
            text = serial.read_text(errors="replace")
            if any(error in text for error in ("SHELL_EXEC_FAIL", "SHELL_FORK_FAIL",
                                               "EWWAYD_CLIENT_FAIL", "WL_NATIVE_FAILED")):
                break
            if marker not in text:
                continue
            qmp(proc, "screendump", filename=str(path), format="ppm")
            magic, dims, maximum, rgb = path.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum) != (b"P6", f"{W} {H}".encode(), b"255"):
                raise RuntimeError("Expected the default native QEMU display")
            if match(rgb):
                qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")
                print(name, flush=True)
                return rgb
        raise RuntimeError(f"Failed {name}, expected {marker}")

    ink = bytes.fromhex("152539")
    paper = bytes.fromhex("f7f9fc")
    active = bytes.fromhex("246bd3")
    mid = W//2
    nx, ny = mid-398, H//2-212

    def line(rgb):
        return b"".join(rgb[(y*W+nx+16)*3:(y*W+nx+152)*3] for y in range(ny+68, ny+101))

    def notes_active(rgb):
        return pixel(rgb, mid-35, H-24) == active

    capture("desktop", "SHELL_READY", lambda d: pixel(d, mid, 2) == ink)
    click(proc, (60, 20))
    capture("menu", "SHELL_MENU 1", lambda d: pixel(d, 230, 118) == paper)
    click(proc, (125, 112))
    empty = capture("notes", "APP_READY notes", notes_active)
    key("ctrl", "spc")
    for ch in "nihao":
        key(ch)
    def candidate_visible(rgb):
        x, y = mid-200, H-138
        box = b"".join(rgb[(row*W+x)*3:(row*W+x+48)*3] for row in range(y,y+28))
        return pixel(rgb, mid+170, H-137) == ink and box.count(b"\xff\xff\xff") > 10

    capture("candidates", "IME_MODE 1", candidate_visible)
    key("spc")
    chinese = capture("chinese", "IME_COMMIT", lambda d: line(d) != line(empty) and
                      line(d).count(bytes.fromhex("253650")) > 10)
    key("ctrl", "spc")
    click(proc, (mid+35, H-50))
    calc = capture("calculator", "APP_READY calc", lambda d: pixel(d, mid+35, H-24) == active)
    # Compare the calculator display after arithmetic with the independently
    # entered value. No keycode, clipboard text or result needs to be logged.
    def display(rgb):
        x, y = mid-42, H//2-194
        return b"".join(rgb[(row*W+x+16)*3:(row*W+x+304)*3] for row in range(y+40,y+96))

    key("1")
    first = capture("one", "APP_READY calc", lambda d: display(d) != display(calc))
    key("5")
    expected = capture("fifteen", "APP_READY calc", lambda d: display(d) != display(first))
    key("esc")
    capture("cleared", "APP_READY calc", lambda d: display(d) == display(calc))
    key("1")
    key("2")
    key("shift", "equal")
    key("3")
    key("ret")
    capture("result", "CALC_RESULT", lambda d: display(d) == display(expected))
    key("ctrl", "c")
    key("alt", "tab")
    capture("switched", "SHELL_SWITCH", notes_active)
    key("ctrl", "v")
    pasted = capture("pasted", "APP_PASTE notes", lambda d: line(d) != line(chinese))
    if "APP_COPY calc" not in serial.read_text(errors="replace"):
        raise RuntimeError("Missing calculator clipboard copy")
    # Recreate the expected text through the keyboard, independent of paste.
    key("backspace")
    key("backspace")
    capture("removed", "APP_PASTE notes", lambda d: line(d) == line(chinese))
    key("1")
    key("5")
    capture("verified", "APP_PASTE notes", lambda d: line(d) == line(pasted))
    click(proc, (nx+548, ny-12))
    capture("closed", "WL_CLOSE 1", lambda d: not notes_active(d))
    key("f2")
    capture("reopened", "APP_READY notes", notes_active)
    text = serial.read_text(errors="replace")
    if "WL_KEY " in text or "WL_MOD " in text or "CALC_RESULT " in text:
        raise RuntimeError("Unexpected input or result trace")
    print("PASS native launcher, pinyin, calculation, Alt+Tab, paste and relaunch", flush=True)


def checked(proc, work, terminal, timeout):
    try:
        scenario(proc, work, terminal, timeout)
    except Exception:
        print((work / "serial.log").read_text(errors="replace")[-3000:])
        if proc.poll() is None:
            qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
        raise


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    if "/bin/wlsession" not in (args.root / "etc/init.rd").read_text():
        parser.error("Build the native Wayland image first")
    with tempfile.TemporaryDirectory() as tmp:
        desktop.run(args, Path(tmp), checked)
