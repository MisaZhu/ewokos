"""P5 NSH source fallback, physical keys, focus cancellation and client damage.
Build wlnsh and libewwl probes with EW_P5_TRACE=yes and a native Wayland image.
Only mutate a disposable rootfs. Use --compiler-change to invalidate all modules.
"""
import argparse
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from test_desktop import PORT, qmp, click, W, H
from test_wayland_native import boot


def fault_server(args, work, apps):
    # Compile the ordinary compositor with a test-only event observer.
    # The installed system and its build products remain untouched.
    tests = PORT.parent / "system/xwin/apps/nsh/tests"
    server = shutil.copytree(args.server_source, work / "ewwayd",
                             ignore=shutil.ignore_patterns("aarch64"))
    (work / "xapps").mkdir()
    shutil.copy2(args.server_source.parent / "xapps/Pinyin.inc", work / "xapps")
    (server / "server.c").rename(server / "actual.c")
    prefix = "#define REJECT_START\n" if args.reject_start else ""
    (server / "server.c").write_text(prefix + (tests / "restart_server.c").read_text())
    target = apps / "ewwayd/ewwayd"
    subprocess.run(["make", "-j6", "-C", server, "ARCH=aarch64", "ARCH_VER=v8",
                    "HW=" + os.getenv("HW", "virt"),
                    "BSP_LFLAGS=" + os.getenv("BSP_LFLAGS", "-lbsp -larch_virt"),
                    "SYS_DIR=" + str(PORT.parent / "system"), "TASK=" + str(target),
                    str(target)], check=True)
    shutil.copy2(tests / "recovery.tsx", apps / "nsh/res/App.tsx")


def exercise(proc, work, unused, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    log = work / "serial.log"

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and proc.poll() is None:
            text = log.read_text(errors="replace")
            match = re.search(pattern, text)
            if match:
                return match
            if "P6_WINDOWS_FAIL" in text or "NSH_WL_CLOSE status=1" in text or "abort!!" in text:
                break
            time.sleep(.2)
        raise RuntimeError("Missing " + pattern)

    def press(key, down):
        qmp(proc, "input-send-event", events=[{
            "type": "key", "data": {"down": down, "key": {"type": "qcode", "data": key}}}])
        time.sleep(.15)

    def tap(key):
        press(key, True)
        press(key, False)

    def frame():
        path = work / "test.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        magic, size, maximum, pixels = path.read_bytes().split(b"\n", 3)
        if (magic, size, maximum) != (b"P6", f"{W} {H}".encode(), b"255"):
            raise RuntimeError("Expected native 2560x1440 output")
        return pixels

    def color(rgb):
        deadline = time.monotonic() + 12
        while time.monotonic() < deadline:
            if frame().count(bytes.fromhex(rgb)) > 3000:
                return
            time.sleep(.2)
        raise RuntimeError("Missing count button color " + rgb)

    wait("EWWAYD_READY")
    if args.windows:
        tap("f5")
        pane = wait(r"SHELL_WINDOW 3 1 (\d+) (\d+) 440 320")
        x, y = map(int, pane.groups())
        wait("P6_MODAL_READY")
        color("1a9256")
        click(proc, (x+30, y+30))
        click(proc, (x+220, y+160))
        wait("P6_MODAL_CLICK")
        tap("a")
        wait("P6_WINDOWS_OK")
        wait("SHELL_WINDOW 3 0")
        for key, app, expected in [("f2", "notes", "fffefa"), ("f3", "calc", "395ea0")]:
            tap(key)
            wait("APP_READY " + app)
            tap("f11")
            deadline = time.monotonic() + timeout
            pos = ((H - 120) * W + W - 120) * 3
            for fullscreen in [True, False]:
                while time.monotonic() < deadline:
                    if (frame()[pos:pos+3].hex() == expected) == fullscreen:
                        break
                    time.sleep(.2)
                else:
                    raise RuntimeError(f"Unexpected fullscreen={fullscreen} in {app}")
                if fullscreen:
                    tap("f11")
        print("PASS Notes and Calculator fullscreen pixels beyond 2048")
        print("PASS modal pointer and keyboard routing, maximize, fullscreen, restore, minimize and activate")
        return
    tap("f4")
    if args.reject_start:
        wait("NSH_WL_CLOSE status=1")
        time.sleep(1)
        text = log.read_text(errors="replace")
        if text.count("TEST_REJECT_START") != 1 or "NSH_WL_READY" in text:
            raise RuntimeError("Rejected startup retried or mapped")
        print("PASS rejected startup exits once with failure")
        return
    wait("NSH_WL_READY 0 480x540")
    if args.recovery:
        geometry = r"SHELL_WINDOW 2 1 (\d+) (\d+) 480 540"
        x, y = map(int, wait(geometry).groups())
        color("0969da")
        click(proc, (x + 160, y + 160))
        wait("TEST_DETACH_SHARED")
        wait("NSH_WL_CLOSED 1")
        color("1a9256")
        palette = r"SHELL_WINDOW 3 1 (\d+) (\d+) 360 260"
        if args.palette:
            tap("f5")
            px, py = map(int, wait(palette).groups())
            click(proc, (px + 90, py + 25))
            color("ed8538")
        click(proc, (x + 60, y + 60))
        wait("TEST_RESTART")
        wait(r"(?s)TEST_RESTART.*EWWAYD_READY.*NSH_WL_READY 0")
        x, y = map(int, wait(r"(?s)TEST_RESTART.*" + geometry).groups())
        if args.palette:
            px, py = map(int, wait(r"(?s)TEST_RESTART.*" + palette).groups())
            # Raise the palette before checking the selected color strip.
            click(proc, (px + (35 if px < x else 335), py + 225))
            deadline = time.monotonic() + timeout
            while True:
                pos = ((py + 240) * W + px + 35) * 3
                if frame()[pos:pos+3].hex() == "ed8538":
                    break
                if time.monotonic() > deadline:
                    raise RuntimeError("Palette selection did not survive restart")
                time.sleep(.2)
            click(proc, (px + 348, py - 12))
        color("ce2020")
        click(proc, (x + 160, y + 160))
        color("5655ac")
        click(proc, (x + 468, y - 12))
        wait("NSH_WL_CLOSE status=0")
        text = log.read_text(errors="replace")
        if text.count("NSH_WL_READY 0") != 2 or text.count("NSH_WL_DISCONNECT 0") != 1:
            raise RuntimeError("Unexpected root connection lifecycle")
        print("PASS auxiliary isolation, compositor restart, retained state and close")
        return
    wait(r"P5_CACHE id=\d+ enabled=" + ("0" if args.compiler_change else "1") +
         r" hits=0 misses=1 failed=0")
    color("0969da")
    press("spc", True)
    press("shift", True)
    press("spc", False)
    press("shift", False)
    color("0969da")
    press("ret", True)
    tap("f5")
    pane = wait(r"SHELL_WINDOW 3 1 (\d+) (\d+) 360 260")
    x, y = map(int, pane.groups())
    press("ret", False)
    wait("EW_DAMAGE frame=3")
    log_text = log.read_text(errors="replace")
    copies = re.findall(r"P5_COPY pid=(\d+) pixels=(\d+) rects=(\d+)", log_text)
    pid = next(pid for pid, size, n in copies if size == "93600")
    if [(size, n) for p, size, n in copies if pid == p] != [
            ("93600", "0"), ("5000", "2"), ("5000", "2")]:
        raise RuntimeError(f"Unexpected copy sizes {copies}")
    time.sleep(.3)
    pixels = frame()
    for u, v, expected in [(25, 25, "22aa55"), (320, 225, "9966cc"), (150, 120, "154968")]:
        pos = ((y + v) * W + x + u) * 3
        if pixels[pos:pos+3].hex() != expected:
            raise RuntimeError(f"Incorrect damage pixel at {u},{v}")
    click(proc, (x + 348, y - 12))
    wait("SHELL_WINDOW 3 0")
    color("0969da")
    press("spc", True)
    color("0969da")
    press("spc", False)
    color("1a9256")
    qmp(proc, "screendump", filename=str(work / "keyboard.png"), format="png")
    print("PASS source fallback, physical keys, focus loss, two 50x50 rectangles")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--wlnsh", type=Path)
    parser.add_argument("--probe", type=Path, default=PORT.parent / "system/xwin/libs/ewwl/aarch64/damage_test")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--palette", type=Path, help="Also exercise Palette during --recovery")
    parser.add_argument("--server-source", type=Path, default=PORT.parent / "system/xwin/apps/ewwayd")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--compiler-change", action="store_true")
    mode.add_argument("--recovery", action="store_true")
    mode.add_argument("--windows", action="store_true")
    mode.add_argument("--reject-start", action="store_true")
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "staged")
        apps = args.root / "apps"
        if args.wlnsh:
            shutil.copy2(args.wlnsh, apps / "nsh/wlnsh")
        if args.recovery or args.reject_start:
            if args.palette:
                (apps / "palette").mkdir(exist_ok=True)
                shutil.copy2(args.palette, apps / "palette/palette")
            fault_server(args, work, apps)
            boot(args, work, exercise)
            raise SystemExit(0)
        (apps / "palette").mkdir(exist_ok=True)
        if args.windows:
            shutil.copy2(args.probe.with_name("windows_test"), apps / "palette/palette")
            boot(args, work, exercise)
            raise SystemExit(0)
        shutil.copy2(args.probe, apps / "palette/palette")
        res = apps / "nsh/res"
        source = (res / "Keyboard.tsx").read_text()
        (res / "App.tsx").write_text(source.replace('"#0969da"',
            'presses()===0 ? "#0969da" : presses()===1 ? "#1a9256" : "#ce2020"'))
        if args.compiler_change:
            with (res / "compiler.js").open("a") as compiler:
                compiler.write("\n// changed compiler digest\n")
        boot(args, work, exercise)
