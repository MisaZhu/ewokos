"""P26 real shell line editing, PTY slot bounds and shutdown on a private disk."""
from pathlib import Path
import tempfile
import time

from test_desktop import H, W, move, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait('P11_READY key=terminal ', seat.key('alt', 'ret'))
    seat.wait('P14_COMMIT app=9 x=4 y=184 w=2552 h=1080')
    size = 'P18_PTY rows=21 cols=126 verified=1 slot='
    seat.wait(size+'0')
    move(proc, 2250, 1280)
    time.sleep(.55)

    def input_area():
        time.sleep(.4)
        path = work/'screen.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        pixels = path.read_bytes().split(b'\n', 3)[3]
        if len(pixels) != 3*W*H:
            raise RuntimeError('Unexpected framebuffer dimensions')
        # Include both lines of the default Starship prompt and the edit cursor.
        return pixels[3*W*292:3*W*424]

    # Insert a double-width character in the middle of the shell's real
    # command line and check that the tail and cursor are exactly restored.
    seat.key('a')
    seat.key('b')
    original = input_area()
    seat.key('left')
    seat.wait('IME_MODE 1', seat.key('ctrl', 'spc'))
    for c in 'zhong':
        seat.key(c)
    seat.wait('IME_COMMIT', seat.key('spc'))
    seat.wait('IME_MODE 0', seat.key('ctrl', 'spc'))
    seat.shot('inline')
    inserted = input_area()
    seat.key('left')
    seat.key('right')
    if input_area() != inserted:
        raise RuntimeError('Left and right through wide glyph changed the line')
    seat.key('backspace')
    seat.key('right')
    if inserted == original or input_area() != original:
        raise RuntimeError('Wide deletion left a shifted cursor or stale pixels')
    seat.shot('deleted')

    for slot in range(1, 4):
        seat.wait(size+str(slot), seat.key('ctrl', 'shift', 't'))
        time.sleep(.4)
    before = len(seat.log())
    seat.key('ctrl', 'shift', 't')
    seat.shot('limit')
    if 'P18_PTY ' in seat.log()[before:]:
        raise RuntimeError('Fifth PTY unexpectedly started')
    for slot in (3, 2, 1):
        seat.wait(f'P26_PTY closed slot={slot}', seat.key('ctrl', 'shift', 'w'))
    if input_area() != original:
        raise RuntimeError('Initial PTY lost its command line')
    seat.wait(size+'1', seat.key('ctrl', 'shift', 't'))
    time.sleep(.5)
    for c in 'exit':
        seat.key(c)
    seat.wait('P26_PTY closed slot=1', seat.key('ret'))
    seat.shot('exit')
    if seat.log().count('DAILY_SHELL_REAPED') != 4:
        raise RuntimeError('Closed or exited PTY leaked its shell')
    print('PASS P26 inline CJK insertion, motion and erase, four PTYs, limit, reuse and exit')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
