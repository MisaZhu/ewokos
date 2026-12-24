"""Desktop 2 Shell. Read back the live guest framebuffer and drive the same
pointer regions used by touch. Use a disposable 2560x1440/200% P17+ root."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait('P23_CHROME bar=44 title=88 gap=20')
    s.wait('P16_INIT theme=forest ')

    def tap(x, y=22):
        start = len(s.log())
        click(proc, (x*2, y*2))
        time.sleep(.25)
        return start

    def overlay(module, start):
        s.wait(rf'P15_FRAME epoch=\d+ overlay={module} ', start)

    def pixels(name, samples):
        s.shot(name)
        path = work/'chrome.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected desktop dimensions')
        for x, y, color in samples:
            pos = (W*y+x)*3
            if data[pos:pos+3].hex() != color:
                raise RuntimeError(f'{name} at {x},{y}: {data[pos:pos+3].hex()} expected {color}')

    pixels('desktop', [(860, 30, '171e1a'), (204, 42, '9ccfa6')])
    s.wait('P17_ACTION help', tap(22))
    s.key('esc')
    overlay(8, tap(68))
    s.shot('launcher')
    overlay(0, s.key('esc'))
    overlay(64, tap(1236))
    overlay(0, s.key('esc'))
    overlay(32, tap(1090))
    s.shot('control')
    overlay(64, tap(980,400))
    overlay(0, tap(1230,82))
    s.wait('P14_SPACE space=2 move=0', tap(158))
    pixels('workspace', [(292, 42, '9ccfa6')])
    s.wait('P14_SPACE space=1 move=0', tap(114))
    s.wait('P15_OVERLAY module=4', tap(364))
    s.shot('layout')
    s.wait('P14_MODE space=1 mode=1', tap(434, 185))
    s.wait('P15_OVERLAY module=4', tap(364))
    s.wait('P14_MODE space=1 mode=3', tap(658, 185))
    start = tap(500, 670)
    s.wait('P15_ACTION source=0 op=1 arg=9', start)
    s.wait('P11_READY key=terminal ', start)
    s.wait('P14_COMMIT app=9 x=4 y=184 w=2552 h=1080', start)
    focus, inactive = 'a7d9ae', '34463b'
    pixels('single', [(2, 650, focus), (2557, 650, focus), (640, 95, focus), (640, 1266, focus)])
    start = s.key('alt', 'e')
    s.wait('P14_COMMIT app=12 x=1290 y=184 w=1266 h=1080', start)
    s.wait('P14_COMMIT app=9 x=4 y=184 w=1266 h=1080', start)
    pixels('split', [(420, 95, inactive), (1620, 95, focus)])
    tap(160, 70)
    pixels('refocus', [(420, 95, focus), (1620, 95, inactive)])
    overlay(16, tap(290))
    s.shot('overview')
    s.wait('P15_ACTION source=16 op=15 ', tap(960, 340))
    s.shot('picked')
    if s.log().count('P15_START attempt=') != 1:
        raise RuntimeError('Unexpected resident restart')
    print('PASS P23 real Help, logo, notices, control, workspaces, layout, Dock, focus and overview')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
