"""P25 live customization and pending display profile on a private guest disk."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait("P16_INIT theme=forest config=0")
    seat.wait(r"P15_FRAME epoch=\d+ overlay=8 ", seat.key("alt", "spc"))
    for char in "settings":
        seat.key(char)
    seat.wait("P11_READY key=settings ", seat.key("ret"))
    seat.wait("P16_APP key=settings id=4 preview=0 ")
    x, y, w, h = map(int, seat.wait(r"P14_COMMIT app=10 x=(\d+) y=(\d+) w=(\d+) h=(\d+)"))
    if w < 2300 or h < 980:
        raise RuntimeError(f"Expected the full-width Settings tile, got {w}x{h}")

    def tap(a, b):
        start = len(seat.log())
        click(proc, (x+2*a, y+2*b))
        time.sleep(.32)
        return start

    def style(field, value, a, b):
        start = tap(a, b)
        seat.wait(f"P25_STYLE field={field} value={value}", start)
        seat.wait("P16_APP key=settings id=4 preview=0 ", start)

    def wallpaper(name):
        seat.wait("P14_SPACE space=2 move=0", seat.key("alt", "2"))
        # Park the hardware cursor outside the comparison region. Its exact
        # footprint is part of screendump, including the initial centre cursor.
        move(proc, 80, H//2)
        seat.shot(name)
        path = work / "desktop.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != 3 * W * H:
            raise RuntimeError("Unexpected screen resolution")
        seat.wait("P14_SPACE space=1 move=0", seat.key("alt", "1"))
        time.sleep(.35)
        return b"".join(data[3*(row*W+W//4):3*(row*W+3*W//4)] for row in range(H//4, 3*H//4))

    seat.shot("appearance")
    original = wallpaper("endor")
    style(1, 2, w//2-140, 310)
    solid = wallpaper("solid")
    if solid.count(bytes.fromhex("171e1a")) < W*H//5 or original == solid:
        raise RuntimeError("Solid wallpaper did not replace Endor")
    style(1, 1, 790, 310)
    dawn = wallpaper("dawn")
    if any(sum(a != b for a, b in zip(dawn, other)) < len(dawn)//4 for other in (original, solid)):
        raise RuntimeError("Missing distinct Dawn wallpaper")
    style(2, 0, 550, 364)
    style(3, 1, 990, 418)
    seat.shot("custom")
    style(4, 0, w//2-95, 472)
    if wallpaper("restored") != original:
        raise RuntimeError("Reset did not restore theme wallpaper")

    tap(104, 138)
    seat.shot("display")
    tap(810, 157)
    seat.wait("WL_DPI_SAVE requested=2111 active=3111 verified=1", tap(w//2-58, 34))
    seat.shot("saved")
    if seat.log().count("P11_START key=settings\n") != 1:
        raise RuntimeError("Settings process restarted")
    print("PASS P25 Endor, solid, Dawn, icon tint, font, restore and pending DPI")


if __name__ == "__main__":
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
