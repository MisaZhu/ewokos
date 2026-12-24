"""Drive the P25 Settings client through QMP with a disposable guest disk."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    for c in 'settings':
        s.key(c)
    s.wait('P11_READY key=settings ', s.key('ret'))
    x, y = map(int, s.wait(r'P14_COMMIT app=10 x=(\d+) y=(\d+) w=2552 h=1080'))
    s.shot('appearance')

    def tap(a, b):
        start = len(s.log())
        click(proc, (x+2*a, y+2*b))
        time.sleep(.4)
        return start

    def pref(action, value, a, b):
        s.wait(f'P25_PREF action={action} value={value} ok=1', tap(a, b))

    def content():
        # Ignore bar, title, cursor parking position, Dock and adjacent tiles.
        move(proc, 2100, 910)
        time.sleep(.3)
        path = work/'settings.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        return b''.join(data[3*(row*W+x):3*(row*W+x+1200)] for row in range(y, y+740))

    # Leaving an unapplied theme must cancel it before opening a new route.
    s.wait('P16_APP key=settings id=2 preview=1 ', tap(752, 112))
    start = tap(104, 186)
    s.wait('P16_SETTINGS cancel id=0 ok=1', start)
    s.wait('P16_APP key=settings id=4 preview=0 ', start)
    s.shot('desktop')
    before = content()
    pref(2, 1, 1010, 283)
    if before == content():
        raise RuntimeError('Clock selection did not repaint')
    pref(2, 0, 496, 283)

    tap(104, 234)
    pref(9, 1, 630, 138)
    s.shot('tiled')
    pref(9, 3, 1120, 138)
    tap(104, 282)
    pref(3, 1, 1010, 138)
    s.shot('pinyin')
    pref(3, 0, 496, 138)

    # Select a route by keyboard search, then re-read after a server write.
    tap(86, 34)
    for c in 'clock':
        s.key(c)
    s.shot('search')
    s.key('ret')
    time.sleep(.25)
    pref(2, 1, 1010, 283)
    pref(2, 0, 496, 283)

    tap(104, 474)
    s.shot('apps')
    first, = s.wait(r'P25_PREF action=(12|13) value=1 ok=1', tap(1210, 114))
    pref(25-int(first), 1, 1210, 114)
    tap(104, 378)
    s.shot('network')
    tap(104, 426)
    s.shot('power')
    tap(104, 330)
    pref(20, 0, 1010, 90)
    s.shot('shortcuts')
    before = content()
    s.key('ctrl', 'comma')
    if before == content():
        raise RuntimeError('Ctrl+, did not leave shortcuts')

    start = s.key('alt', 'ret')
    s.wait('P11_READY key=terminal ', start)
    x, y = map(int, s.wait(r'P14_COMMIT app=10 x=(\d+) y=(\d+) w=1266 h=1080', start))
    s.shot('compact')
    before = content()
    tap(104, 282)
    pref(3, 1, 478, 138)
    pref(3, 0, 152, 138)
    s.shot('compact-input')
    if before == content():
        raise RuntimeError('Compact detail did not replace navigation')
    tap(34, 34)
    if before != content():
        raise RuntimeError('Back did not restore compact navigation')
    if s.log().count('P11_START key=settings\n') != 1:
        raise RuntimeError('Settings process restarted')
    print('PASS P25 preview rollback, clock, layout, IME, search, pin, reload, Ctrl+, and compact navigation')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
