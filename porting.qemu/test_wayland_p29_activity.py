"""P29 Activity Monitor on an isolated guest. Never request process termination."""
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait("P16_INIT theme=forest config=0")
    seat.wait(r"P15_FRAME epoch=\d+ overlay=8 ", seat.key("alt", "spc"))
    for char in "activity":
        seat.key(char)
    x, y, w, h = map(int, seat.wait(
        r"P14_COMMIT app=7 x=(\d+) y=(\d+) w=(\d+) h=(\d+)", seat.key("ret")))
    width, height = w//2, h//2
    if width < 825 or height < 470:
        raise RuntimeError(f"Expected full-size monitor, got {width}x{height}")

    def tap(a, b):
        click(proc, (x + 2*a, y + 2*b))
        move(proc, 8, H-32)
        time.sleep(.35)

    def frame():
        seat.log()
        path = work / "monitor.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != 3 * W * H:
            raise RuntimeError("Unexpected display dimensions")
        return data

    def strip(data, a, b, c, d):
        return b"".join(data[3*(row*W+x+2*a):3*(row*W+x+2*c)] for row in range(y+2*b, y+2*d))

    def table(data):
        return strip(data, 6, 108, width-6, height-122)

    def tab(i):
        unit = min(width//2, 462)/5
        middle = int(160+(i+.5)*unit)
        if i:
            tap(middle, 30)
        if strip(frame(), middle-34, 12, middle+34, 48).count(bytes.fromhex("9ccfa6")) < 5000:
            raise RuntimeError(f"Theme or tab selection failed at {i}")

    seat.shot("cpu")
    tab(0)
    for i, name in enumerate(["memory", "energy", "disk", "network"], start=1):
        tab(i)
        seat.shot(name)
    tap(32, 30)
    seat.shot("menu")
    tap(90, 86)
    seat.shot("paused")
    before = table(frame())
    time.sleep(1.2)
    if before != table(frame()):
        raise RuntimeError("Pause did not freeze the process table")
    tap(80, 80)
    ascending = table(frame())
    tap(80, 80)
    descending = table(frame())
    if sum(a != b for a, b in zip(ascending, descending)) < 1000:
        raise RuntimeError("Sort did not reverse")
    tap(width-78, 30)
    for ch in "zzzz":
        seat.key(ch)
    seat.shot("empty")
    empty = table(frame())
    if empty == descending:
        raise RuntimeError("Missing search response")
    tap(width-30, 30)
    if table(frame()) != descending:
        raise RuntimeError("Clear did not restore filtered processes")
    tap(80, 124)
    seat.shot("selected")
    if table(frame()).count(bytes.fromhex("9ccfa6")) < width*80:
        raise RuntimeError("Selected process highlight missing")
    tap(80, 30)
    seat.shot("details")
    details = frame()
    seat.key("esc")
    seat.shot("dismissed")
    restored = frame()
    if sum(a != b for a, b in zip(table(details), table(restored))) < 20000:
        raise RuntimeError("No details dialog or failed dismissal")
    if table(restored).count(bytes.fromhex("9ccfa6")) < width*80:
        raise RuntimeError("Selection lost while dismissing details")
    print("PASS P29 Activity Monitor live tabs, pause, sort, search, inspect and Esc")


if __name__ == "__main__":
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work/"image"
        subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                        "-d", args.root, disk, "512M"], check=True)
        guest_home(args.root, disk, install=True)
        boot_image(args, work, exercise, disk)
