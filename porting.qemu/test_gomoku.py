"""Launch installed Gomoku on the virt Misa desktop, play at center and verify the reply.

Build the virt kernel and X system with NSH=yes first. Pass --rootfs to
test a prepared tree, and --output DIR to keep serial.log and screenshots.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, click, move, qmp
from test_nsh_gallery import machine, wait_for


def image(work, rootfs):
    root = work / "rootfs"
    for file in ("nsh/nsh", "gomoku/gomoku", "gomoku/res/App.tsx", "gomoku/res/engine.ts"):
        if not (rootfs / "apps" / file).is_file():
            raise RuntimeError(f"Missing /apps/{file}, build X with NSH=yes")
    shutil.copytree(rootfs, root)
    init = root / "etc/init.rd"
    profile = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt Misa startup profile")
    init.write_text(profile.replace(session, "") + "\n@/bin/sleep 4\n"
                    "@/bin/session -t /dev/tty0 /apps/gomoku/gomoku\n")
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


def exercise(proc, work, out, timeout):
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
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
    pitch = round((right-left)/16)
    save("before.png")
    click(proc, (x, y))
    # Sample only inside the board. Ignore the pointer and other desktop changes.
    while time.monotonic() < deadline:
        data = frame()
        black = white = 0
        for row in range(top, bottom):
            line = data[(row*W+left)*3:(row*W+right)*3]
            if abs(row-y) < pitch//2:
                center = (x-left)*3
                black += line[center-pitch*2:center+pitch*2].count(b"\x2b\x33\x32")
            white += line.count(b"\xf7\xf5\xeb")
        if min(black, white) > pitch*pitch*.04:
            save("reply.png")
            print(f"Gomoku center click ({x}, {y}): black={black}, white={white}")
            return
        time.sleep(.4)
    save("missing-reply.png")
    raise RuntimeError("Expected a central black stone and white computer reply")


def run(args, work):
    out = (args.output or work).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log = out / "serial.log"
    log.write_text("")
    cmd = machine(image(work, args.rootfs), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("tcg", "hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, work, out, args.timeout)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rootfs", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
