"""Exercise six daily applications via real Wayland input on a disposable virt disk."""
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


def exercise(proc, work, _, timeout, *, sound=False, soft=False):
    from test_desktop import click, qmp, W, H
    assert "QMP" in json.loads(proc.stdout.readline())
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    start = 0

    def log():
        return (work / "serial.log").read_text(errors="replace")

    def wait(pattern):
        nonlocal start
        end = min(deadline, time.monotonic()+35)
        while time.monotonic() < end and proc.poll() is None:
            match = re.search(pattern, log()[start:])
            if match:
                start += match.end()
                print(match.group(), flush=True)
                return match.groups()
            time.sleep(.1)
        raise TimeoutError(pattern)

    def key(*names):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=n) for n in names],
            **{"hold-time": 60})
        time.sleep(.22)

    def shot(name):
        time.sleep(.5)
        qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")

    def pixels():
        path = work / "content.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]

        def region(dx, dy, width, height):
            i = (W*(y+dy)+x+dx)*3
            return b"".join(data[i+j*W*3:i+(j*W+width)*3] for j in range(height))
        return region

    wait("EWWAYD_READY")
    for idx, mode in enumerate(("files", "terminal", "settings", "images", "editor", "calendar")):
        click(proc, (90, 20))
        wait("SHELL_MENU 1")
        click(proc, (270, 490))
        wait("SHELL_PAGE 2")
        click(proc, (116, 115+54*idx))
        pos = start
        x, y = map(int, wait(rf"SHELL_WINDOW {idx+7} 1 (\d+) (\d+) 720 540"))
        start = pos
        wait("DAILY_READY "+mode)
        time.sleep(.5)

        def hit(dx, dy=26):
            click(proc, (x+dx, y+dy))

        if mode == "settings":
            # The initial service reply and the first frame can arrive in either order.
            start = pos
            wait("DAILY_SETTINGS dark=0 volume=100" if sound else "DAILY_SETTINGS dark=0")
        if mode == "images":
            assert re.search(r"DAILY_IMAGE [1-9]\d*x[1-9]\d*", log()[pos:start])
        shot(mode)
        if mode == "files":
            hit(243)
            for k in ("a", "b", "c", "ret"):
                key(k)
            wait("DAILY_EDITOR loaded=1")
            key("h")
            key("i")
            key("ctrl", "s")
            wait("DAILY_SAVED verified=1")
            # The caret must follow proportional "hi" at its real advance.
            time.sleep(.35)
            saved = pixels()(23, 106, 32, 22)
            hit(48, 72)
            wait("DAILY_FILES count=")
            hit(169, 119)
            wait("DAILY_EDITOR loaded=1")
            shot("reopened")
            region = pixels()
            assert region(23, 106, 32, 22) == saved
            assert any(region(i, 106, 2, 22) == bytes.fromhex("2364bc")*44
                       for i in range(31, 43))
        elif mode == "terminal":
            # Keys and Enter in another workspace must not reach this shell.
            click(proc, (446, 20))
            key("x")
            key("ret")
            click(proc, (402, 20))
            time.sleep(.4)
            assert "DAILY_COMMAND" not in log()[start:]
            if soft:
                click(proc, (W-65, 20))
                for i, j in ((2, 1), (3, 3), (5, 2), (8, 1), (4, 4), (8, 1), (7, 2), (8, 4)):
                    click(proc, (W//2-360+72*i+36, H-12-260+52*j+26))
                click(proc, (W-65, 20))
            else:
                for k in ("e", "c", "h", "o", "spc", "o", "k", "ret"):
                    key(k)
            wait("DAILY_COMMAND")
            time.sleep(1)
            shot("command")
            # The first two glyphs of shell stdout must equal the argument "ok"
            # rendered at the end of the command line, beyond the prompt.
            region = pixels()
            result = region(22, 89, 21, 20)
            assert result != bytes.fromhex("15273e")*420
            assert any(region(i, 66, 21, 20) == result for i in range(200, 600))
        elif mode == "settings":
            hit(648, 95)
            wait("DAILY_SETTINGS dark=1")
            if sound:
                hit(544, 190)
                wait("DAILY_SETTINGS dark=1 volume=90")
            hit(637)
            wait("DAILY_SETTINGS dark=0 volume=100" if sound else "DAILY_SETTINGS dark=0")
        elif mode == "images":
            hit(190)
            wait("DAILY_ZOOM 125")
            hit(100)
            wait("DAILY_ZOOM 100")
        elif mode == "editor":
            key("a")
            hit(46)
            wait("DAILY_SAVED verified=1")
        else:
            pattern = r"DAILY_CALENDAR (\d+) (\d+) (\d+)"
            hit(672)
            year, month, _day = map(int, wait(pattern))
            hit(514)
            old_year, old_month, _day = map(int, wait(pattern))
            assert 12*year+month == 12*old_year+old_month+1
            hit(590)
            assert tuple(map(int, wait(pattern)))[:2] == (old_year, old_month)
        hit(708, -12)
        if mode == "terminal":
            wait("DAILY_SHELL_REAPED")
        wait("DAILY_EXIT "+mode+" 0")
        time.sleep(.4)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--daily", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=320)
    parser.add_argument("--sound", action="store_true")
    parser.add_argument("--soft", action="store_true")
    args = parser.parse_args()
    sys.path.insert(0, str(PORT))
    from test_wayland_native import boot
    with tempfile.TemporaryDirectory() as folder:
        work = Path(folder)
        if args.daily:
            args.root = shutil.copytree(args.root, work / "private")
            shutil.copy2(args.daily, args.root / "apps/daily/daily")
        boot(args, work, partial(exercise, sound=args.sound, soft=args.soft))
