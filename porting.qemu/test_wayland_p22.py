"""P22 Widget++ headless controls: verify actual rendered output and virtual scrolling."""
from pathlib import Path
import shutil
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def crop(x, y, w, h):
        time.sleep(.28)
        raw = work/'crop.ppm'
        qmp(proc, 'screendump', filename=str(raw), format='ppm')
        data = raw.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        return b''.join(data[3*(row*W+x):3*(row*W+x+w)] for row in range(y, y+h))

    def search(app):
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        for letter in app:
            s.key(letter)
        s.wait('P11_READY key='+app+' ', s.key('ret'))
        time.sleep(.45)

    search('notes')
    click(proc, (840, 620))
    # Compare independently typed content to a mid-string splice. Exclude
    # shell pixels, the clock and pointer. A failed launch cannot pass by
    # comparing two identical empty crops.
    def field():
        return crop(500, 308, 650, 380)

    empty = field()
    for c in 'abc':
        s.key(c)
    reference = field()
    if reference == empty:
        raise RuntimeError('Notes did not accept physical keyboard input')
    s.key('ctrl', 'a')
    s.key('a')
    s.key('c')
    s.key('left')
    s.key('b')
    s.key('end')
    if reference != field():
        raise RuntimeError('Left, insertion, End did not reproduce abc')
    s.key('shift', 'left')
    if reference == field():
        raise RuntimeError('Selection not visible')
    s.shot('selection')
    s.key('ctrl', 'c')
    s.key('backspace')
    if reference == field():
        raise RuntimeError('Selection not deleted')
    s.key('ctrl', 'v')
    if reference != field():
        raise RuntimeError('Selection clipboard roundtrip failed')
    s.key('ctrl', 'spc')
    for c in 'zhong':
        s.key(c)
    s.wait('IME_COMMIT', s.key('spc'))
    s.key('ctrl', 'spc')
    if reference == field():
        raise RuntimeError('IME did not change editor pixels')
    s.shot('ime')
    s.key('backspace')
    if reference != field():
        raise RuntimeError('Backspace did not erase exactly one Chinese scalar')
    s.key('esc')
    blurred = field()
    s.key('q')
    if blurred != field():
        raise RuntimeError('Blurred editor accepted input')
    s.wait('P14_SPACE space=2 move=0', s.key('alt','2'))
    search('files')
    move(proc, 500, 720)

    def rows():
        return crop(20, 485, W-100, 450)

    def wheel(direction):
        for down in (True, False):
            qmp(proc, 'input-send-event', events=[
                {'type': 'btn', 'data': {'button': 'wheel-'+direction, 'down': down}}])
        time.sleep(.18)

    before=rows()
    s.shot('files-before')
    for _ in range(10):
        wheel('down')
    if before == rows():
        raise RuntimeError('Virtual list did not advance')
    s.shot('files-scrolled')
    for _ in range(12):
        wheel('up')
    if before != rows():
        raise RuntimeError('Virtual list did not recover its initial rows')
    s.log()
    print('PASS P22 native caret, selection, clipboard, IME, blur and virtual rows')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root.resolve(), work/'root')
        home = args.root/'home/misa'
        home.mkdir(parents=True, exist_ok=True)
        for i in range(440):
            (home/f'P22-row-{i:04d}').write_text('fixture')
        boot(args, work, exercise)
