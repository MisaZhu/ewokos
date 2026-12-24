"""P27 thumbnail, pointer context and drag/drop on a disposable guest disk."""
from pathlib import Path
import struct
import subprocess
import tempfile
import time
import zlib

from test_desktop import W, H, button, click, move, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


RED, BLUE = bytes.fromhex('d12569'), bytes.fromhex('18b1f3')


def fixture():
    # A deterministic 224 by 112 RGB test pattern, larger than a cache cell.
    def chunk(tag, data):
        return struct.pack('>I', len(data))+tag+data+struct.pack('>I', zlib.crc32(tag+data))

    header = struct.pack('>2I5B', 224, 112, 8, 2, 0, 0, 0)
    scan = b'\0'+RED*112+BLUE*112
    return (b'\x89PNG\r\n\x1a\n'+chunk(b'IHDR', header)+
            chunk(b'IDAT', zlib.compress(scan*112))+chunk(b'IEND', b''))


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait(r'P15_FRAME epoch=\d+ overlay=8 ', seat.key('alt', 'spc'))
    for key in 'files':
        seat.key(key)
    seat.wait('P11_READY key=files ', seat.key('ret'))
    seat.wait('P14_COMMIT app=8 x=4 y=184 w=2552 h=1080')

    def point(x, y):
        return 4+x*2, 184+y*2

    def pixels(x, y, w, h):
        raw = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(raw), format='ppm')
        data = raw.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected guest resolution')
        x, y = point(x, y)
        return b''.join(data[3*(row*W+x):3*(row*W+x+w*2)] for row in range(y, y+h*2))

    def verify(area, minimum):
        # Bilinear upsampling can round individual channels by one unit.
        # Keep the area requirement for both halves, and account for that
        # rounding without accepting a similarly coloured theme icon.
        from collections import Counter
        counts = Counter(zip(area[::3], area[1::3], area[2::3]))
        for ink in RED, BLUE:
            found = sum(n for pixel, n in counts.items()
                        if max(abs(a-b) for a, b in zip(pixel, ink)) <= 1)
            if found < minimum:
                raise RuntimeError(f'Missing {ink.hex()} thumbnail pixels ({found})')

    def drag_image():
        move(proc, *point(500, 143))
        button(proc, True)
        move(proc, *point(485, 132))
        move(proc, *point(472, 93))
        button(proc, False)
        move(proc, *point(1180, 460))

    seat.shot('list')
    verify(pixels(222, 118, 100, 50), 850)
    if RED in pixels(222, 168, 100, 50):
        raise RuntimeError('Malformed file reuses image content')
    def colours(y):
        rgb = pixels(234, y, 36, 34)
        return len(set(zip(rgb[::3], rgb[1::3], rgb[2::3])))

    if colours(176) > 32 or colours(226) < 80:
        raise RuntimeError('Expected a plain fallback and detailed JPEG thumbnail')
    click(proc, point(1100, 34))
    seat.shot('grid')
    verify(pixels(222, 68, 1040, 122), 3000)
    click(proc, point(1100, 34))
    move(proc, *point(500, 143))
    before = pixels(450, 112, 376, 310)
    for down in (True, False):
        qmp(proc, 'input-send-event', events=[
            {'type': 'btn', 'data': {'button': 'right', 'down': down}}])
        time.sleep(.2)
    seat.shot('context')
    popup = pixels(450, 112, 376, 310)
    if sum(a != b for a, b in zip(before, popup)) < 50000:
        raise RuntimeError('Right click did not show context menu')
    seat.key('esc')
    time.sleep(.35)
    drag_image()
    seat.shot('confirm')
    if pixels(450, 112, 376, 310) in (popup, before):
        raise RuntimeError('Missing move confirmation')
    click(proc, point(545, 335))
    time.sleep(.2)
    verify(pixels(222, 118, 100, 50), 850)
    drag_image()
    click(proc, point(730, 335))
    time.sleep(.65)
    seat.shot('moved')
    if RED in pixels(222, 118, 100, 50):
        raise RuntimeError('Source still visible after move')
    if seat.log().count('P11_START key=files\n') != 1:
        raise RuntimeError('Files restarted')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work/'wayland.img'
        subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                        '-d', args.root.resolve(), disk, '512M'], check=True)
        owner = guest_home(args.root, disk, install=True)
        payload = fixture()
        (work/'valid').write_bytes(payload)
        (work/'invalid').write_bytes(b'not a PNG')
        example = Path(__file__).resolve().parents[1]/'docs/webpages/images/shots/desktop.jpg'
        (work/'photo').write_bytes(example.read_bytes())
        commands = ['mkdir /home/misa/Box', 'write valid /home/misa/demo.png',
                    'write invalid /home/misa/invalid.png', 'write photo /home/misa/photo.jpg']
        for item in ('Box', 'demo.png', 'invalid.png', 'photo.jpg'):
            for field in ('uid', 'gid'):
                commands.append(f'set_inode_field /home/misa/{item} {field} {owner[field]}')
        subprocess.run(['debugfs', '-w', '-f', '-', disk], cwd=work, check=True,
                       text=True, input='\n'.join(commands)+'\n')
        boot_image(args, work, exercise, disk, snapshot=False)

        def contents(name):
            return subprocess.check_output(['debugfs', '-R', 'cat /home/misa/'+name, disk])

        if (contents('Box/demo.png') != payload or contents('demo.png') or
                contents('invalid.png') != b'not a PNG' or contents('photo.jpg') != example.read_bytes()):
            raise RuntimeError('Unexpected on-disk result of drag and drop')
        print('PASS P27 list/grid PNG and JPEG thumbnails, context, cancel and verified pointer move')
