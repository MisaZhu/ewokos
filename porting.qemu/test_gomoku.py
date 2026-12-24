"""Launch installed Gomoku on the virt Misa desktop, play at center and verify the reply.

Pass --native for the Widget++ build. The original game requires NSH=yes. Pass --rootfs to
test a prepared tree, and --output DIR to keep serial.log and screenshots.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, click, controls, move, qmp
from test_nsh_gallery import machine, wait_for


def image(work, rootfs, native):
    root = work / "rootfs"
    if native:
        app = "GomokuNative/GomokuNative"
        files = (app, "GomokuNative/res/icon.png")
    else:
        app = "gomoku/gomoku"
        files = (app, "nsh/nsh", "gomoku/res/App.tsx", "gomoku/res/engine.ts")
    for file in files:
        if not (rootfs / "apps" / file).is_file():
            raise RuntimeError(f"Missing /apps/{file}, rebuild the X desktop")
    shutil.copytree(rootfs, root)
    if native:
        # Exercise the native app independently even on images containing both games.
        for name in ("gomoku", "nsh"):
            other = root / "apps" / name
            if other.is_dir():
                shutil.rmtree(other)
    init = root / "etc/init.rd"
    profile = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt Misa startup profile")
    init.write_text(profile.replace(session, "") + "\n@/bin/sleep 4\n"
                    f"@/bin/session -t /dev/tty0 /apps/{app}\n")
    disk = work / "gomoku.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def board_bounds(frame):
    # Find broad rows of the canvas wood fill, independent of window placement.
    wood = bytes.fromhex("edc384")
    rows = []
    for y in range(0, H, 4):
        row = frame[y*W*3:(y+1)*W*3]
        if row.count(wood) > 300:
            rows.append((y, row.find(wood)//3, row.rfind(wood)//3))
    if len(rows) < 50:
        return None
    return min(r[1] for r in rows), rows[0][0], max(r[2] for r in rows), rows[-1][0]


def exercise(proc, work, out, timeout, native):
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    if native:
        wait_for(proc, out / "serial.log", "GOMOKU_NATIVE_READY", deadline)
    else:
        wait_for(proc, out / "serial.log", "nsh: loaded /apps/gomoku/res/App.tsx", deadline)

    def frame():
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError("Expected 2560x1440 guest display")
        return data

    def save(name):
        qmp(proc, "screendump", filename=str(out / name), format="png")

    move(proc, 2370, 1150)
    while time.monotonic() < deadline:
        bounds = board_bounds(frame())
        if bounds:
            break
        time.sleep(.4)
    else:
        save("missing-board.png")
        raise RuntimeError("No rendered Gomoku board")
    left, top, right, bottom = bounds
    x, y = (left+right)//2, (top+bottom)//2
    pitch = round((right-left+5)/16)
    colors = [bytes.fromhex(c) for c in ("2b3332", "f7f5eb", "157864")]

    def coords(col, row):
        return x+col*pitch, y+row*pitch

    def region(data, cx, cy, radius):
        return b"".join(data[(r*W+cx-radius)*3:(r*W+cx+radius)*3]
                        for r in range(cy-radius, cy+radius))

    def check(name, pairs, hints=0, as_white=False):
        counts = [pairs + int(as_white), pairs, hints]
        # Detect actual intersections so subsequent clicks never overwrite the AI.
        while time.monotonic() < deadline:
            data = frame()
            stones = [set(), set(), set()]
            for row in range(-7, 8):
                for col in range(-7, 8):
                    tile = region(data, *coords(col, row), pitch//2)
                    for points, color in zip(stones, colors):
                        if tile.count(color) > pitch*pitch*.04:
                            points.add((col, row))
            if (list(map(len, stones)) == counts and stones[int(as_white)] == played
                    and (not as_white or (0, 0) in stones[0])):
                save(name + ".png")
                print(name, "black, white, hints:", *counts, flush=True)
                return stones[1]
            time.sleep(.3)
        save("missing-" + name + ".png")
        raise RuntimeError(f"Expected black, white and hint counts {counts} at {name}")

    # Control positions in the default 480x640 layout relative to the board center.
    def control(dx, dy):
        return x+round(dx*pitch/28), y+round(dy*pitch/28)

    save("before.png")
    played = {(0, 0)}
    click(proc, (x, y))
    white = check("reply", 1)
    high = control(-44, 260)
    click(proc, high)
    if region(frame(), *high, pitch//2).count(bytes.fromhex("16755d")) < pitch*pitch*.2:
        save("missing-high.png")
        raise RuntimeError("High difficulty did not become selected")
    choices = [(1, 0), (1, -1), (-1, 1), (0, 1), (0, -1), (2, -1), (-1, 0)]
    for name in ("second", "third", "game"):
        point = next(p for p in choices if p not in played and p not in white)
        click(proc, coords(*point))
        played.add(point)
        white = check(name, len(played))

    click(proc, control(-166, 318))  # Undo the latest pair.
    played.remove(point)
    check("undo", 3)
    click(proc, control(-38, 318))
    check("hint", 3, 1)
    click(proc, control(128, 318))  # Restart and confirm.
    click(proc, control(115, 318))
    played.clear()
    check("restart", 0)

    if native:
        click(proc, control(166, 260))  # White starts with an AI move on center.
        check("white", 0, as_white=True)
        title = controls(frame())
        if not title:
            raise RuntimeError("Missing window controls")
        click(proc, (title[0]+28, title[1]))
        while time.monotonic() < deadline:
            data = frame()
            title, bounds = controls(data), board_bounds(data)
            if title and title[0] < 80 and bounds and bounds[2]-bounds[0] > 900:
                break
            time.sleep(.3)
        else:
            save("missing-wide.png")
            raise RuntimeError("No maximized board")
        left, top, right, bottom = bounds
        x, y = (left+right)//2, (top+bottom)//2
        pitch = round((right-left+5)/16)
        check("maximized", 0, as_white=True)
        played.add((1, 0))
        click(proc, coords(1, 0))
        check("wide", 1, as_white=True)


def run(args, work):
    out = (args.output or work).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log = out / "serial.log"
    log.write_text("")
    cmd = machine(image(work, args.rootfs, args.native), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("tcg", "hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, work, out, args.timeout, args.native)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--native", action="store_true", help="Run the standalone Widget++ game")
    parser.add_argument("--rootfs", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
