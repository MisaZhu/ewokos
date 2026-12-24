"""P18 capture: private disk readback, lock isolation, encode timing and save failure."""
from pathlib import Path
import re
import secrets
import shutil
import struct
import subprocess
import tempfile
import time
import zlib

from test_desktop import W, H, qmp
from test_wayland_native import boot
from test_wayland_p15_recovery import set_password
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def tool(n):
        s.wait('P18_TOOLS open', s.key('ctrl', 'alt', 'u'))
        return s.key(str(n))

    def move(x, y):
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, W), ('y', y, H)]])
        time.sleep(.12)

    def press(down):
        qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
        time.sleep(.14)

    def drag(x, y, u, v):
        move(x, y)
        press(True)
        move(u, v)
        press(False)

    def save(w, h, marks=0):
        name, length = s.wait(r'P18_PNG name=([\w.-]+) bytes=(\d+) marks='+str(marks), s.key('ret'))
        expected.append((name, int(length), w, h, marks))
        s.key('esc')

    def measure(scene):
        start = tool(5)
        s.wait('P18_SELECT mode=5', start)
        drag(320, 330, 800, 720)
        probe = s.wait(r'P18_PROBE w=320 h=180 frames=6 elapsed_ms=(\d+) avg_us=(\d+) peak_us=(\d+) bytes=(\d+)', start)
        elapsed, avg, peak, size = map(int, probe)
        if elapsed < 2500 or not 0 < avg <= peak or size <= 0:
            raise RuntimeError(f'Invalid trace {probe}')
        print(f'PASS {scene} 6 PNG samples 320x180 elapsed_ms={elapsed} avg_us={avg} peak_us={peak} bytes={size}')
        s.key('esc')

    s.wait(f'P18_EDIT mode=1 x=0 y=0 w={W} h={H}', tool(1))
    if work.name == 'blocked':
        s.wait('P18_SAVE_FAILED', s.key('ret'))
        s.shot('save-failed')
        if 'P18_PNG' in s.log():
            raise RuntimeError('Success on invalid directory')
        print('PASS failed save on invalid ~/Shots')
        return
    save(W, H)
    s.wait('P18_SELECT mode=2', tool(2))
    drag(799, 699, 400, 400)
    s.wait('P18_EDIT mode=2 x=400 y=400 w=400 h=300')
    drag(450, 450, 1000, 800)
    s.key('backspace')
    drag(460, 460, 1024, 800)
    s.shot('annotated')
    save(400, 300, 1)
    s.wait('P18_SELECT mode=4', tool(4))
    drag(800, 800, 800, 800)
    s.wait('P18_PICK x=800 y=800')
    s.shot('color')
    s.key('esc')
    measure('wallpaper')
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    time.sleep(.6)
    dims = s.wait(r'P18_EDIT mode=3 x=(\d+) y=(\d+) w=(\d+) h=(\d+)', tool(3))
    if tuple(dims[2:]) not in re.findall(r'P14_RENDER key=editor w=(\d+) h=(\d+)', s.log()):
        raise RuntimeError(f'Window bounds mismatch {dims}')
    save(*map(int, dims[2:]))
    s.wait('P15_OVERLAY module=64', tool(9))
    s.shot('notifications')
    s.key('esc')
    measure('editor')
    s.wait('P18_EDIT mode=1', tool(1))
    s.wait('WL_LOCKED', s.key('ctrl', 'alt', 'l'))
    s.key('ctrl', 'alt', 'u')
    s.key('1')
    s.key('ret')
    if 'P18_' in s.log().split('WL_LOCKED')[-1]:
        raise RuntimeError('Capture activity while locked')
    print('PASS capture cancelled on lock and capture shortcuts suppressed')


def readback(work):
    for name, length, w, h, marks in expected:
        data = subprocess.check_output(['debugfs', '-R', 'cat /home/misa/Shots/'+name, work/'wayland.img'])
        assert len(data) == length and data[:8] == b'\x89PNG\r\n\x1a\n'
        (args.output/name).write_bytes(data)
        i = 8
        blocks = []
        while i < length:
            n, tag = struct.unpack_from('>I4s', data, i)
            assert zlib.crc32(data[i+4:i+8+n]) == struct.unpack_from('>I', data, i+8+n)[0]
            if tag == b'IHDR':
                assert struct.unpack_from('>IIBB', data, i+8) == (w, h, 8, 2)
            if tag == b'IDAT':
                blocks.append(data[i+8:i+8+n])
            i += n+12
        assert i == length and tag == b'IEND'
        rgb = zlib.decompress(b''.join(blocks))
        stride = 1+3*w
        assert len(rgb) == h*stride and not any(rgb[::stride])
        if marks:
            for x, y in [(60, 60), (w-1, h-1)]:
                offset = stride*y+3*x+1
                assert rgb[offset:offset+3] == bytes.fromhex('ff4141')
        print(f'PASS PNG readback {w}x{h} marks={marks} bytes={length}')


if __name__ == '__main__':
    args = arguments()
    base, source = args.output, args.root
    for case in ('normal', 'blocked'):
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)/case
            args.root = shutil.copytree(source, work/'root')
            args.output = base/case
            expected = []
            set_password(args.root, ''.join(secrets.choice('qwertyuiop') for _ in range(7)))
            if case == 'blocked':
                (args.root/'home/misa').mkdir(exist_ok=True, parents=True)
                (args.root/'home/misa/Shots').write_text('unrelated file')
            boot(args, work, exercise)
            readback(work)
