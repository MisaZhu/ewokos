"""Test real pointer targets and motion preference on two private boots."""
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, button, click, move, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    start_reduced = int(work.name == 'restart')

    def rgb():
        dest = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(dest), format='ppm')
        data = dest.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Not 2560x1440')
        return data

    def crop(image, x, y, w, h):
        return b''.join(image[3*(r*W+x):3*(r*W+x+w)] for r in range(y, y+h))

    def tip():
        return crop(rgb(), 18, 104, 296, 56)

    # Both modes keep labels visible on hover. No click is required.
    move(proc, 1050, 410)
    base = tip()
    move(proc, 130, 38)
    s.shot('hover')
    hovered = tip()
    if hovered == base or hovered.count(bytes.fromhex('202a24')) < 8000:
        raise RuntimeError('Missing launcher tooltip')
    move(proc, 1050, 410)
    if tip() != base:
        raise RuntimeError('Stale tooltip on pointer exit')

    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    for c in 'settings':
        s.key(c)
    s.wait('P11_READY key=settings ', s.key('ret'))
    x, y = map(int, s.wait(r'P14_COMMIT app=10 x=(\d+) y=(\d+) w=2552 h=1080'))
    theme = r'P16_APP key=settings id=4 preview=0 bg=\w+ reduced='
    s.wait(theme+str(start_reduced))
    time.sleep(.4)
    click(proc, (x+208, y+372))
    s.shot('desktop')

    def check_motion(reduced):
        frame = rgb()
        for column in (0, 1):
            pixels = crop(frame, x+2*(345+column*510), y+2*394, 72, 24)
            selected = pixels.count(bytes.fromhex('9ccfa6')) > 1400
            if selected != (column == reduced):
                raise RuntimeError('Incorrect Motion preference highlight')

    check_motion(start_reduced)
    target = 1-start_reduced
    move(proc, x+2*(1010 if target else 496), y+2*400)
    begin = len(s.log())
    button(proc, True)
    s.shot('pressed')
    if 'P25_PREF action=22 ' in s.log()[begin:]:
        raise RuntimeError('Preference triggered on down instead of release')
    button(proc, False)
    move(proc, 2100, 910)
    s.wait(f'P25_PREF action=22 value={target} ok=1', begin)
    s.wait(theme+str(target), begin)
    s.shot('changed')
    check_motion(target)
    if s.log().count('P11_START key=settings\n') != 1:
        raise RuntimeError('Settings process restarted')
    # A newly launched client reads the new setting without a shell restart.
    start = s.key('f2')
    s.wait('P11_READY key=notes ', start)
    s.wait(r'P16_APP key=notes id=4 preview=0 bg=\w+ reduced='+str(target), start)
    s.shot('notes')
    s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
    s.wait('P14_SPACE space=1 move=0', s.key('alt', '1'))
    s.log()


if __name__ == '__main__':
    args = arguments()
    base = args.output
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp)/'image'
        subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                        '-d', args.root, disk, '512M'], check=True)
        guest_home(args.root, disk, install=True)
        for name in ('initial', 'restart'):
            work = Path(tmp)/name
            work.mkdir()
            args.output = base/name
            boot_image(args, work, exercise, disk, snapshot=False)
            stored = subprocess.check_output(['debugfs', '-R',
                'cat /home/misa/.config/ewdesktop/theme.json', disk])
            if json.loads(stored)['reduced'] != int(name == 'initial'):
                raise RuntimeError('Wrong persisted reduced motion value')
    print('PASS P30 tooltip, press and release, live motion preference, disk, relaunch, workspace and restart')
