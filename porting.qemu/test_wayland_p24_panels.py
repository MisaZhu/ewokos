"""Desktop 2 panels on an unmodified P17+ root in a disposable guest."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait('P16_INIT theme=forest ')
    s.wait(r'WL_SERVICES_READY [^\n]*volume=0 brightness=0')

    def tap(x, y):
        start = len(s.log())
        click(proc, (2*x, 2*y))
        time.sleep(.25)
        return start

    def overlay(module, start):
        s.wait(rf'P15_FRAME epoch=\d+ overlay={module} ', start)
        time.sleep(.2)

    def panel():
        path = work / 'panel.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != 3*W*H:
            raise RuntimeError('Expected 2560x1440')
        return data

    def region(data, x, y, w, h):
        return b''.join(data[3*(row*W+x*2):3*(row*W+(x+w)*2)] for row in range(y*2, (y+h)*2))

    overlay(32, tap(1090, 22))
    s.shot('control')
    before = panel()
    for y in (264, 316):
        status = region(before, 1150, y, 92, 48)
        if status.count(bytes.fromhex('a2b3a7')) < 30:
            raise RuntimeError('Missing unavailable-device reading')
        start = tap(1210, y+24)
        if 'P15_ACTION source=32 op=0 ' not in s.log()[start:] or 'P15_OVERLAY module=0' in s.log()[start:]:
            raise RuntimeError('An unavailable control responded')
    overlay(32, s.key('tab'))
    s.shot('focused-input')
    if region(before, 864, 152, 388, 52) == region(panel(), 864, 152, 388, 52):
        raise RuntimeError('Keyboard focus did not move to input source')
    start = s.key('ret')
    s.wait('IME_MODE 1', start)
    overlay(0, start)
    overlay(32, s.key('alt', 'c'))
    s.wait('IME_MODE 0', tap(1160, 178))
    for mode, x in [(1, 1058), (2, 1187), (0, 928)]:
        overlay(32, s.key('alt', 'c'))
        s.shot(f'profile-{mode}')
        start = tap(x, 230)
        s.wait(f'P17_MODE mode={mode} ', start)
        overlay(0, start)
    overlay(32, s.key('alt', 'c'))
    overlay(0, tap(320, 300))
    overlay(32, s.key('alt', 'c'))
    s.wait('P11_READY key=settings ', tap(926, 458))
    s.wait('SHELL_WINDOW 9 0 ', s.key('alt', 'f4'))

    # Save one actual screenshot so the notification test never relies on
    # artificially populating the compositor's private service history.
    s.wait('P18_TOOLS open', s.key('ctrl', 'alt', 'u'))
    s.wait('P18_EDIT mode=1 ', s.key('1'))
    s.wait('P18_PNG name=', s.key('ret'))
    s.key('esc')
    overlay(32, s.key('alt', 'c'))
    overlay(64, tap(980, 400))
    s.shot('notifications')
    history = panel()
    # With one page, Tab selects Clear independently of the number of rows.
    overlay(64, s.key('tab'))
    start = s.key('ret')
    s.wait('P15_ACTION source=64 op=21 ', start)
    overlay(64, start)
    s.shot('empty')
    empty = panel()
    if region(history, 870, 110, 340, 70) == region(empty, 870, 110, 340, 70):
        raise RuntimeError('Clear did not change notification content')
    overlay(32, tap(908, 210))
    overlay(0, tap(1230, 82))
    if s.log().count('P15_START attempt=') != 1:
        raise RuntimeError('Shell restarted')
    print('PASS P24 hardware absence, focus, IME, profiles, dismissal, settings, capture notice, clear and back')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
