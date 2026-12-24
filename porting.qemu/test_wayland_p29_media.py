"""Exercise P29 Images and Media on the disposable Wayland QEMU root."""
from collections import Counter
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments
from test_wayland_p27_drag import RED, BLUE, fixture


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)

    def launch(name, app_id):
        seat.wait(r'P15_FRAME epoch=\d+ overlay=8 ', seat.key('alt', 'spc'))
        for key in name:
            seat.key(key)
        start = seat.key('ret')
        seat.wait('P11_READY key='+name+' ', start)
        seat.wait(f'P14_COMMIT app={app_id} x=4 y=184 w=2552 h=1080', start)

    def tap(x, y):
        click(proc, (4+2*x, 184+2*y))

    def crop(x, y, width, height):
        dest = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(dest), format='ppm')
        rgb = dest.read_bytes().split(b'\n', 3)[3]
        if len(rgb) != W*H*3:
            raise RuntimeError('Unexpected resolution')
        x, y = 4+2*x, 184+2*y
        return b''.join(rgb[3*(row*W+x):3*(row*W+x+2*width)] for row in range(y, y+2*height))

    def palette(area):
        return Counter(zip(area[::3], area[1::3], area[2::3]))

    def expect(area, colour, count):
        pixels = sum(n for rgb, n in palette(area).items()
                     if max(abs(a-b) for a, b in zip(rgb, colour)) <= 1)
        if pixels < count:
            raise RuntimeError(f'Expected {count} {colour.hex()} pixels, got {pixels}')

    launch('images', 11)
    seat.shot('thumbnails')
    thumbs = crop(8, 60, 180, 144)
    for ink in (RED, BLUE):
        expect(thumbs, ink, 4000)
    if len(palette(crop(210, 70, 120, 94))) < 100:
        raise RuntimeError('No JPEG thumbnail')
    tap(95, 126)
    seat.shot('photo')
    expect(crop(530, 190, 60, 80), RED, 18000)
    expect(crop(700, 190, 60, 80), BLUE, 18000)
    if tuple(RED) in palette(crop(40, 190, 30, 50)):
        raise RuntimeError('Image was not fitted')
    tap(630, 250)
    seat.shot('zoom')
    expect(crop(40, 190, 30, 50), RED, 5600)
    tap(1170, 250)
    seat.shot('pan')
    expect(crop(530, 190, 60, 80), BLUE, 18000)
    tap(1194, 30)
    seat.shot('fit')
    expect(crop(530, 190, 60, 80), RED, 18000)
    if tuple(RED) in palette(crop(40, 190, 30, 50)):
        raise RuntimeError('Stale zoom margins')
    tap(134, 30)
    seat.shot('jpeg')
    photo = crop(470, 165, 300, 180)
    if len(palette(photo)) < 1000:
        raise RuntimeError('Next image was not decoded')
    status = crop(8, 505, 360, 34)
    tap(134, 30)
    seat.shot('decode-error')
    if status == crop(8, 505, 360, 34) or photo != crop(470, 165, 300, 180):
        raise RuntimeError('Corrupt file did not report an error while keeping the previous image')
    tap(30, 30)
    seat.shot('back')
    expect(crop(8, 60, 180, 144), BLUE, 4000)
    seat.wait('P14_SPACE space=2 move=0', seat.key('alt', '2'))
    launch('media', 16)

    def frame():
        # Within the video itself, away from the mouse and transport.
        return crop(482, 133, 300, 180)

    def changed(a, b):
        return sum(x != y for x, y in zip(a, b)) > 10000

    seat.shot('video')
    initial = frame()
    if len(palette(initial)) < 1000:
        raise RuntimeError('Missing local video')
    tap(691, 510)
    seat.shot('playing')
    playing = frame()
    if not changed(initial, playing):
        raise RuntimeError('No video playback')
    tap(691, 510)
    seat.shot('paused')
    paused = frame()
    time.sleep(.55)
    if paused != frame() or not changed(playing, paused):
        raise RuntimeError('Pause did not freeze an advanced frame')
    tap(925, 462)
    seat.shot('seek')
    sought = frame()
    if not changed(paused, sought) or not changed(initial, sought):
        raise RuntimeError('Timeline did not seek')
    # The 14 dp round thumb protrudes above the 6 dp track. A correct
    # fill alone can conceal a thumb stuck at the origin.
    ink = crop(200, 462, 1, 1)[:3]
    expect(crop(900, 456, 50, 2), ink, 32)
    tap(505, 510)
    seat.shot('restart')
    if changed(initial, frame()):
        raise RuntimeError('Restart did not return to the first frame')
    log = seat.log()
    if 'ONLINE_AUDIO_READY' in log or any(log.count('P11_START key='+k+'\n') != 1
                                          for k in ('images', 'media')):
        raise RuntimeError('Unexpected PCM playback or client restart')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work/'wayland.img'
        subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                        '-d', args.root.resolve(), disk, '512M'], check=True)
        owner = guest_home(args.root, disk, install=True)
        example = Path(__file__).resolve().parents[1]/'docs/webpages/images/shots/desktop.jpg'
        commands = []
        for name, payload in [('01.png', fixture()), ('02.jpg', example.read_bytes()),
                              ('03.png', b'not a PNG')]:
            (work/name).write_bytes(payload)
            commands.append(f'write {name} /home/misa/{name}')
            for field in ('uid', 'gid'):
                commands.append(f'set_inode_field /home/misa/{name} {field} {owner[field]}')
        subprocess.run(['debugfs', '-w', '-f', '-', disk], cwd=work, check=True,
                       text=True, input='\n'.join(commands)+'\n')
        boot_image(args, work, exercise, disk, snapshot=False)
        print('PASS P29 thumbnails, zoom, pan, fit, next JPEG, corrupt PNG, muted MP4 playback, pause, seek, restart')
