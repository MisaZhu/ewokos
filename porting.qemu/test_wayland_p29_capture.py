"""P29 capture and modal feedback on a private QEMU guest."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def rect(x, y, w, h):
        path = work/'capture.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != 3*W*H:
            raise RuntimeError('Unexpected framebuffer')
        return b''.join(data[3*(W*r+x):3*(W*r+x+w)] for r in range(y, y+h))

    def tap(x, y):
        start = len(s.log())
        click(proc, (x, y))
        time.sleep(.35)
        return start

    def move(x, y):
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, W), ('y', y, H)]])
        time.sleep(.16)

    def drag(x, y, u, v):
        for down, a, b in [(True, x, y), (False, u, v)]:
            move(a, b)
            qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
            time.sleep(.2)

    def region():
        s.wait('P18_TOOLS open', s.key('ctrl', 'alt', 'u'))
        s.wait('P18_SELECT mode=2', s.key('2'))

    region()
    outside = rect(224, 554, 120, 100)
    inside = rect(602, 514, 100, 100)
    drag(400, 350, 1200, 966)
    s.wait('P18_EDIT mode=2 x=400 y=350 w=801 h=617')
    if rect(224, 554, 120, 100) != bytes(v//2 for v in outside) or rect(602, 514, 100, 100) != inside:
        raise RuntimeError('Invalid crop mask')
    drag(500, 400, 800, 700)
    s.shot('selection')

    def marked():
        return rect(500, 400, 6, 160).count(bytes.fromhex('ff4141')) > 750

    if not marked():
        raise RuntimeError('Missing preview mark')
    s.key('tab')  # Move toolbar
    s.key('right')
    s.shot('undo-focus')
    s.key('spc')
    if marked():
        raise RuntimeError('Keyboard Undo failed')
    tap(1520, 48)
    drag(500, 400, 800, 700)
    s.shot('moved')
    if not marked():
        raise RuntimeError('Second annotation missing')
    s.wait(r'P18_PNG name=\S+ bytes=[1-9]\d+ marks=1', tap(1750, H-54))
    s.shot('saved')
    tap(1870, H-54)
    region()
    s.key('esc')
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    for c in 'settings':
        s.key(c)
    s.wait('P11_READY key=settings ', s.key('ret'))
    x, y, w, h = map(int, s.wait(r'P14_COMMIT app=10 x=(\d+) y=(\d+) w=(\d+) h=(\d+)'))
    time.sleep(.5)

    def hit(a, b):
        tap(x+2*a, y+2*b)

    def modal():
        return rect(x+w//2-390, y+h//2-150, 780, 300)

    def closed():
        if modal() != idle:
            raise RuntimeError('Underlying controls changed, or dialog not dismissed')

    hit(194, 34)
    idle = modal()
    hit(270, 212)
    s.shot('error')
    if modal().count(bytes.fromhex('a53145')) < 160:
        raise RuntimeError('Missing restore error dialog')
    s.key('esc')
    closed()
    hit(52, 212)
    s.shot('confirm')
    confirm = modal()
    if confirm.count(bytes.fromhex('9ccfa6')) < 10000:
        raise RuntimeError('Confirmation action is not visible')
    s.key('tab')
    s.shot('cancel-focus')
    if modal() == confirm:
        raise RuntimeError('Keyboard focus did not move')
    s.key('ret')
    closed()
    hit(52, 212)
    hit(52, 212)  # backdrop, must not re-open Save
    closed()
    hit(52, 212)
    tap(x+w//2+164, y+h//2+74)
    s.shot('confirmed')
    closed()
    if rect(x+24, y+h-120, 480, 96).count(bytes.fromhex('9ccfa6')) < 10000:
        raise RuntimeError('Missing saved state feedback')
    if s.log().count('P18_PNG name=') != 1:
        raise RuntimeError('Unexpected capture after cancellation')
    print('PASS P29 selection mask, annotation undo, toolbar move, save, cancel, gallery error/confirm and modal focus')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
