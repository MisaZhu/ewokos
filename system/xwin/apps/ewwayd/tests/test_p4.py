"""Test P4 binaries on the 2560x1440 native virt image without changing the source root."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
NAMES = ("notes", "calc", "counter", "palette", "gallery", "gomoku", "activity")


def exercise(proc, work, args):
    from test_desktop import W, H, click, pixel, qmp
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    deadline = time.monotonic() + args.timeout
    dock = (-35, 35, -105, 105)

    def log():
        data = serial.read_text(errors="replace")
        if any(s in data for s in ("SHELL_EXEC_FAIL", "SHELL_FORK_FAIL", "EWWAYD_CLIENT_FAIL",
                                   "SESSION_FAIL", "WL_NATIVE_FAILED", "EWWL_PALETTE_FAIL", "EWWAYD_REJECT")):
            raise RuntimeError("Guest failure")
        return data

    def wait(text, count=1):
        while time.monotonic() < deadline and proc.poll() is None:
            if log().count(text) >= count:
                return
            time.sleep(.15)
        raise RuntimeError("Missing " + text)

    def inspect(name, check):
        path = work / "p4.ppm"
        until = min(deadline, time.monotonic() + 15)
        while time.monotonic() < until:
            log()
            qmp(proc, "screendump", filename=str(path), format="ppm")
            magic, dims, maximum, rgb = path.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum) != (b"P6", f"{W} {H}".encode(), b"255"):
                raise RuntimeError("Expected default native display")
            if check(rgb):
                if args.output:
                    qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")
                print(name, flush=True)
                return rgb
            time.sleep(.25)
        raise RuntimeError("Missing pixels for " + name)

    def dock_click(i):
        click(proc, (W//2+dock[i], H-50))

    def active(i, data):
        return pixel(data, W//2+dock[i], H-24) == bytes.fromhex("246bd3")

    def launch(i, menu=False, twice=False):
        mark = f"SHELL_WINDOW {i} 1 "
        count = log().count(mark) + 1
        if menu:
            n = log().count("SHELL_MENU 1")
            click(proc, (94, 20))
            wait("SHELL_MENU 1", n+1)
            inspect("menu", lambda d: pixel(d, 230, 118) == bytes.fromhex("f7f9fc"))
            click(proc, (128, 114+i*54))
        else:
            dock_click(i)
            if twice:
                dock_click(i)
        wait(mark, count)
        match = re.findall(mark + r"(\d+) (\d+) (\d+) (\d+)", log())[-1]
        x, y, w, h = map(int, match)
        if log().count(f"SHELL_LAUNCH {i}\n") != count:
            raise RuntimeError("Unexpected launch count for " + NAMES[i])
        def visible(d):
            if i < 4 and not active(i, d):
                return False
            if pixel(d, x+w//2, y-5) != bytes.fromhex("243552"):
                return False
            # An actual content buffer, sampled independently of the decoration.
            return len({pixel(d, xx, yy) for xx in range(x+8, x+w-16, 6)
                        for yy in range(y+8, y+h-16, 6)}) > 12
        inspect(NAMES[i] + str(count), visible)
        return x, y, w, h

    def close(i, rect):
        x, y, w, _ = rect
        mark = f"SHELL_WINDOW {i} 0 "
        count = log().count(mark)+1
        click(proc, (x+w-12, y-12))
        wait(mark, count)
        if i < 4:
            inspect(NAMES[i] + "-closed", lambda d: not active(i, d))

    wait("WL_NATIVE uid=100 xdev=absent")
    wait("SHELL_READY 2560x1440")
    if args.session:
        wait("SESSION_HEALTH_OK")
        wait("SHELL_WINDOW 0 1 ")
        wait("SESSION_DELAYED")
        click(proc, (W//2+135, H-120))
        wait("stage=cancelled")
        wait("SESSION_ALIAS_OK")
        wait("app=org.ewokos.counter stage=external")
        wait("app=org.ewokos.counter stage=failed")
        wait("SESSION_LIMIT_OK")
        wait("event=timeout", 15)
        wait("SESSION_RECOVERED")
        inspect("quota-recovered", lambda d: active(0, d))
        if (log().count("SHELL_LAUNCH 0\n") != 1 or "SHELL_WINDOW 0 0 " in log()
                or "SHELL_LAUNCH 2\n" in log() or "SHELL_WINDOW 3 1 " in log() or "EWWAYD_CONNECTION_LIMIT" not in log()):
            raise RuntimeError("Session state changed unexpectedly")
        print("PASS session handshake, launch, cancel, quota, timeout, recovery")
        return
    palette = launch(3)
    x, y, w, h = palette
    inspect("red", lambda d: pixel(d, x+40, y+h-20) == bytes.fromhex("e24555"))
    click(proc, (x+90, y+23))
    inspect("orange", lambda d: pixel(d, x+40, y+h-20) == bytes.fromhex("ed8538"))
    notes = launch(0, menu=True)
    x, y, w, h = notes
    click(proc, (x+w-40, y+20))
    wait("APP_PASTE notes")
    inspect("pasted", lambda d: any(pixel(d, xx, yy) == bytes.fromhex("253650")
                                    for xx in range(x+24, x+102) for yy in range(y+70, y+98)))
    dock_click(3)
    inspect("switch", lambda d: active(3, d) and not active(0, d))
    close(3, palette)
    inspect("restored", lambda d: active(0, d))
    close(0, notes)
    close(3, launch(3))
    close(1, launch(1))
    if not args.palette_only:
        rect = launch(2, twice=True)
        x, y, w, h = rect
        green = bytes.fromhex("1f883d")
        before = inspect("counter-button", lambda d: pixel(d, x+282, y+316) == green)
        def counter(d):
            return b"".join(d[((y+dy)*W+x+190)*3:((y+dy)*W+x+290)*3]
                            for dy in range(150, 275))
        click(proc, (x+282, y+316))
        wait("NSH_WL_PRESS 0")
        after = inspect("incremented", lambda d: counter(d) != counter(before))
        other = launch(1)
        for n in range(3):
            dock_click(2)
            inspect(f"counter-refocused-{n}", lambda d: active(2, d) and
                    not active(1, d) and counter(d) == counter(after))
        if log().count("SHELL_LAUNCH 2\n") != 1 or log().count("SHELL_WINDOW 2 1 ") != 1:
            raise RuntimeError("Dock launched a duplicate counter")
        close(2, rect)
        inspect("calc-restored", lambda d: active(1, d))
        close(1, other)
        close(2, launch(2, menu=True))
        for i in (4, 5, 6):
            close(i, launch(i, menu=True))
        wait("NSH_WL_CLOSE status=0", 5)
    for i in range(len(NAMES)):
        if log().count(f"SHELL_WINDOW {i} 1 ") != log().count(f"SHELL_WINDOW {i} 0 "):
            raise RuntimeError("Window left open " + NAMES[i])
    print("PASS P4 launch, clipboard, switch, close, restart")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--apps", type=Path)
    parser.add_argument("--port", type=Path, default=HERE.parents[4] / "porting.qemu")
    parser.add_argument("--bin-dir", type=Path, default=HERE.parent / "aarch64/gk-native")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--palette-only", action="store_true")
    deployment = parser.add_mutually_exclusive_group()
    deployment.add_argument("--p7", action="store_true", help="Deploy under /home/misa/wlp7")
    deployment.add_argument("--font-trial", action="store_true", help="Use /home/misa/wlf with P9 clients as fallback")
    deployment.add_argument("--p10", action="store_true", help="Deploy under /home/misa/wlp10")
    parser.add_argument("--reuse-p9", action="store_true", help="Place P10 external clients in wlp9")
    deployment.add_argument("--p9", action="store_true", help="Deploy under /home/misa/wlp9")
    deployment.add_argument("--p8", action="store_true", help="Deploy under /home/misa/wlp8")
    deployment.add_argument("--p6", action="store_true", help="Deploy under /home/misa/wlp6")
    deployment.add_argument("--p5", action="store_true", help="Deploy under /home/misa/wlp5")
    parser.add_argument("--daily-apps", action="store_true", help="Exercise the nine P9 apps in the GK profile")
    parser.add_argument("--session", action="store_true", help="Trace build, handshake and quota checks")
    parser.add_argument("--native", type=Path, help="Use a regular virt ewwayd with /apps clients")
    args = parser.parse_args()
    if args.font_trial and args.session:
        parser.error("--font-trial uses a separate palette path and cannot use --session")
    if args.reuse_p9 and (not (args.p10 or args.font_trial) or args.palette_only or args.session):
        parser.error("--reuse-p9 requires full --p10 or --font-trial")
    if args.daily_apps and (not (args.p9 or args.p10 or args.font_trial) or args.session):
        parser.error("--daily-apps requires --p9, --p10 or --font-trial without --session")
    if args.session:
        args.p5 = not (args.p6 or args.p7 or args.p8 or args.p9 or args.p10 or args.font_trial)
        args.palette_only = True
    if args.native and (args.p5 or args.p6 or args.p7 or args.p8 or args.p9 or args.p10 or args.font_trial):
        parser.error("Use --p5, --p6, --p7, --p8, --p9, --p10 or --font-trial only with the GK build")
    if not args.palette_only and not args.apps:
        parser.error("--apps is required for NSH")
    sys.path.insert(0, str(args.port.resolve()))
    from test_wayland_native import boot
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.port / "system/build_aarch64_wayland", work / "root")
        args.kernel = args.port / "kernel/kernel8.img"
        if not args.palette_only:
            for app in ("nsh", "activity", "gomoku", "xprocs", "settings"):
                shutil.copytree(args.apps / app / "res", args.root / "apps" / app / "res",
                                dirs_exist_ok=True)
        if args.native:
            shutil.copy2(args.native, args.root / "apps/ewwayd/ewwayd")
            (args.root / "apps/palette").mkdir(exist_ok=True)
            shutil.copy2(args.bin_dir / "palette", args.root / "apps/palette/palette")
            if not args.palette_only:
                shutil.copy2(args.bin_dir / "wlnsh", args.root / "apps/nsh/wlnsh")
        else:
            version = 10 if args.p10 else 9 if args.p9 else 8 if args.p8 else 7 if args.p7 else 6 if args.p6 else 5 if args.p5 else 4
            location = "/home/misa/wlf" if args.font_trial else f"/home/misa/wlp{version}"
            deploy = args.root / location[1:]
            deploy.mkdir(parents=True, exist_ok=True)
            shutil.copy2(args.bin_dir / "ewwayd", deploy / "ewwayd")
            if args.font_trial:
                (deploy.parent / "wlp9").mkdir(exist_ok=True)
                if (args.bin_dir / "cn.ttf").is_file():
                    shutil.copy2(args.bin_dir / "cn.ttf", deploy / "cn.ttf")
            if args.reuse_p9:
                deploy = deploy.parent / "wlp9"
                deploy.mkdir(exist_ok=True)
            for binary in ("palette",) if args.palette_only else ("palette", "wlnsh"):
                target = deploy.parent / "wlp9" if args.font_trial and binary == "palette" else deploy
                shutil.copy2(args.bin_dir / binary, target / binary)
            if args.p9 or args.p10 or args.font_trial:
                for binary in ("daily", "online"):
                    shutil.copy2(args.bin_dir / binary, deploy / binary)
            if (args.p8 or args.p9 or args.p10 or args.font_trial) and (args.bin_dir / "ewok-endor.png").is_file():
                wallpaper = deploy.parent / "wlp8" if args.font_trial else deploy
                wallpaper.mkdir(exist_ok=True)
                shutil.copy2(args.bin_dir / "ewok-endor.png", wallpaper / "ewok-endor.png")
            # Keep the original wlsession account and capability drop.
            obj = work / "session.o"
            src = '#include <ewoksys/proc.h>\nint main(void){return proc_exec("/home/misa/wlp4/ewwayd gk-native");}\n'
            src = src.replace("/home/misa/wlp4", location)
            if args.session:
                src = f'#define DEPLOY "{location}/"\n' + (HERE / "session-probe.c").read_text()
            subprocess.run(["aarch64-none-elf-gcc", "-I", HERE.parent, "-x", "c", "-std=c99", "-D__ewokos__=1",
                            "-fPIC", "-mno-outline-atomics", "-I", args.sdk / "include", "-c", "-",
                            "-o", obj], input=src, text=True, check=True)
            subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                            "--start-group", "-lsocket", "-lewoksys", "-lc", "-lgloss", "-lopenlibm",
                            "--end-group", "-o", args.root / "apps/ewwayd/ewwayd"], check=True)
            if args.session:
                fixture = args.root / "apps/ewwayd/ewwayd"
                shutil.copy2(fixture, deploy / "palette")
                shutil.copy2(fixture, deploy / "wlnsh")
                counter = args.root / "apps/nsh/res/App.tsx"
                counter.parent.mkdir(exist_ok=True, parents=True)
                counter.touch()
        if args.daily_apps:
            from test_p9_apps import scenario
            boot(args, work, scenario)
        else:
            boot(args, work, lambda proc, work, *_: exercise(proc, work, args))


if __name__ == "__main__":
    main()
