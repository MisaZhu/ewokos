"""P29 daily apps, real pointer and keyboard input, cross-client clipboard."""
from pathlib import Path
import re
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments
from test_wayland_p28_notes import contents


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def launch(name, index):
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        for c in name:
            s.key(c)
        mark = s.key('ret')
        s.wait('P11_READY key='+name+' ', mark)
        geometry = s.wait(rf'SHELL_WINDOW {index} 1 (\d+) (\d+) (\d+) (\d+)', mark)
        time.sleep(.65)
        tiled = re.findall(rf'P14_COMMIT app={index+1} x=(\d+) y=(\d+) w=(\d+) h=(\d+)', s.log()[mark:])
        return map(int, tiled[-1] if tiled else geometry)

    def space(n):
        s.wait(f'P14_SPACE space={n} move=0', s.key('alt', str(n)))
        time.sleep(.3)

    def hit(a, b):
        click(proc, (x+2*a, y+2*b))
        time.sleep(.32)

    def pixels(a, b, width, height):
        path = work/'daily.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != 3*W*H:
            raise RuntimeError('Unexpected framebuffer')
        return b''.join(data[3*(W*r+x+2*a):3*(W*r+x+2*(a+width))]
                        for r in range(y+2*b, y+2*(b+height)))

    x, y, w, h = launch('calc', 1)
    if (w, h) != (720, 856):
        raise RuntimeError('Expected floating calculator')
    for pos in [(51, 123), (306, 321), (136, 189), (265, 387)]:
        hit(*pos)  # 7 + 5 =
    s.shot('calculator')
    hit(326, 56)
    s.shot('history')
    hit(326, 175)  # Copy the first history result, not the expression.

    space(2)
    x, y, w, h = notes = tuple(launch('notes', 0))
    hit(380, 34)
    s.wait(r'P28_NOTE saved=0 revision=\d+ verified=1')
    s.shot('pasted-result')

    space(1)
    x, y, w, h = launch('palette', 3)
    hit(32, 88)
    s.shot('palette')
    fixed = pixels(23, 76, 1, 1)
    if fixed != bytes.fromhex('e24555')*4:
        raise RuntimeError('Unexpected fixed swatch '+fixed.hex())
    s.key('t')
    s.key('1')
    s.shot('theme')
    accent = pixels(23, 76, 1, 1)
    if accent == fixed or accent != accent[:3]*4:
        raise RuntimeError('Missing theme preview')
    space(2)
    x, y, w, h = notes
    hit(274, 34)
    hit(380, 34)
    s.wait(r'P28_NOTE saved=1 revision=\d+ verified=1')
    s.shot('pasted-accent')
    (work/'expected').write_bytes(b'#'+accent[:3].hex().upper().encode())

    space(3)
    x, y, w, h = launch('calendar', 12)
    month = pixels(12, 12, 180, 48)
    hit(w//2-35, 35)
    if pixels(12, 12, 180, 48) == month:
        raise RuntimeError('Month did not advance')
    hit(w//2-105, 35)
    if pixels(12, 12, 180, 48) != month:
        raise RuntimeError('Today did not restore the month')
    hit(w//4, h//4)
    s.shot('calendar')
    footer = pixels(12, h//2-50, 200, 44)
    s.key('right')
    s.shot('next-day')
    if pixels(12, h//2-50, 200, 44) == footer:
        raise RuntimeError('Keyboard selection did not advance')
    s.log()


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        boot(args, work, exercise)
        disk = work/'wayland.img'
        if contents(disk, 0) != b'12' or contents(disk, 1) != (work/'expected').read_bytes():
            raise RuntimeError('Clipboard readback did not match arithmetic and sampled theme')
        print('PASS P29 calculator history, palette, clipboard to Notes, calendar pointer and keyboard')
