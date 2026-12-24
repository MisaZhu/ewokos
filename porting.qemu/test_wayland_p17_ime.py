"""P17 physical and on-screen text input with Pinyin candidates."""
from pathlib import Path
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    s.key('ctrl', 'spc')
    for letter in 'biji':
        s.key(letter)
    s.wait('P15_PINYIN commit', s.key('spc'))
    s.key('ctrl', 'spc')
    s.shot('search')
    s.wait('P11_READY key=notes ', s.key('ret'))
    x, y = map(int, s.wait(r'P14_TILE space=1 mode=3 app=1 x=(\d+) y=(\d+)'))
    time.sleep(.45)
    click(proc, (x+720, y+290))

    def sample():
        time.sleep(.4)
        path = work/'text.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        return b''.join(data[3*(row*W+x+506):3*(row*W+x+786)]
                        for row in range(y+130, y+206))

    s.wait('P17_ACTION keyboard', s.key('ctrl', 'alt', 'k'))
    s.wait('P14_COMMIT app=1 x=4 y=184 w=2552 h=520')
    s.shot('keyboard')
    s.key('q')
    physical = sample()
    s.key('backspace')
    if physical == sample():
        raise RuntimeError('Physical keyboard did not edit')
    click(proc, (W//2-648, H-388))
    s.shot('soft-q')
    if physical != sample():
        raise RuntimeError('Soft and physical q differ')
    start = len(s.log())
    click(proc, (W//2-648, H-76))
    s.wait('IME_MODE 1', start)
    for char in 'zhong':
        row, col = next((row, line.index(char)) for row, line in
                        enumerate(['qwertyuiop','asdfghjkl',' zxcvbnm']) if char in line)
        click(proc, (W//2-648+144*col, H-388+104*row))
    s.shot('candidate')
    start = len(s.log())
    click(proc, (W//2-344, H-602))
    s.wait('IME_COMMIT', start)
    s.shot('committed')
    if sample() == physical:
        raise RuntimeError('Candidate not committed to Notes')
    print('PASS Pinyin launcher, physical/soft key equality, Pinyin candidate strip and Notes commit')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
