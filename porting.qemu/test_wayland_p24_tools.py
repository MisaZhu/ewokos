"""P24 native overlays. Real local pointer and keyboard events on a private disk."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def tap(x, y, marker):
        start = len(s.log())
        click(proc, (x * 2, y * 2))
        s.wait(marker, start)

    def guide():
        s.wait('P17_ACTION help', s.key('alt', 'f1'))

    def key(marker, *codes):
        s.wait(marker, s.key(*codes))

    def patch(x, y, width, height):
        path = work / 'native-panel.ppm'
        time.sleep(.25)
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W * H * 3:
            raise RuntimeError('Expected 2560×1440')
        return b''.join(data[3*(row*W+x*2):3*(row*W+(x+width)*2)]
                        for row in range(y*2, (y+height)*2))

    guide()
    s.shot('guide')
    tap(587, 75, 'P20_MENU open')
    before = patch(406, 307, 400, 55)
    s.key('end')
    s.key('left')
    key('P20_SESSION op=3 ok=1', 'ret')
    if before == patch(406, 307, 400, 55):
        raise RuntimeError('Safe-next status did not change')
    s.shot('safe-once')
    tap(762, 449, 'P20_SESSION op=4 ok=1')
    tap(855, 247, 'P24_PANEL dismissed')

    guide()
    tap(686, 75, 'P19_MENU open')
    s.key('home')
    key('P19_COMMAND op=1 ok=1', 'ret')
    s.key('right')
    key('P19_COMMAND op=2 ok=1', 'ret')
    s.shot('plugin')
    key('P19_COMMAND op=5 ok=1', '5')
    tap(120, 420, 'P24_PANEL dismissed')

    guide()
    tap(786, 75, 'P18_TOOLS open')
    # Read a frame edge far from the pointer. The cursor itself cannot
    # produce a false positive, and the same target must accept keyboard focus.
    x, y = 368, 424
    idle = patch(x, y, 7, 58)
    move(proc, 455*2, 455*2)
    if patch(x, y, 7, 58) == idle:
        raise RuntimeError('Missing hover stroke')
    move(proc, 640*2, 289*2)
    s.key('home')
    s.key('down')
    s.key('down')
    if patch(390, 433, 145, 37).count(bytes.fromhex('9ccfa6')) < 1000:
        raise RuntimeError('Missing keyboard focus')
    s.shot('tools')
    key('P18_CALC open', 'ret')
    s.key('2')
    s.key('shift', 'equal')
    s.key('3')
    s.key('ret')
    key('P18_CALC copied', 'ctrl', 'c')
    key('P18_HISTORY count=1 paused=0', 'alt', 'v')
    s.key('home')
    s.key('down')
    key('P18_HISTORY count=1 paused=1', 'ret')
    key('P18_HISTORY count=1 paused=0', 'p')
    s.key('home')
    key('P18_HISTORY selected', 'ret')
    key('P18_HISTORY count=1 paused=0', 'alt', 'v')
    key('P18_HISTORY count=0 paused=0', 'c')
    key('P24_PANEL dismissed', 'esc')
    if s.log().count('P15_START attempt=') != 1:
        raise RuntimeError('Resident restarted')
    print('PASS P24 pointer, help, session, plugins, arrow navigation, hover, calculator and sparse history')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
