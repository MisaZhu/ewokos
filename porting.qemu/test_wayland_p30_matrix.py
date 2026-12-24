"""Boot five real ramfb modes twice, check both locales, pointer targets and text."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import qmp
from test_wayland_native import PORT, boot_image
from test_wayland_p14 import private_disk
from test_wayland_p17_keys import Seat

MODES = [(1280, 720, 100), (1920, 1080, 150), (2560, 1440, 200),
         (2560, 1600, 200), (1080, 1920, 150)]


def check(args, mode):
    width, height, scale = mode
    name = f'{width}x{height}-{scale}'
    args.scale = scale
    samples = {"status": [], "title": []}

    def exercise(proc, work, _, timeout):
        s = Seat(proc, work, timeout, width=width, height=height, scale=scale)
        s.wait(f'WL_OUTPUT 0 x=0 w={width} h={height}')
        s.wait('P23_CHROME bar=44 ')

        def dp(n):
            return round(n * scale / 100)

        def tap(x, y):
            start = len(s.log())
            if not 0 <= x < width or not 0 <= y < height:
                raise RuntimeError('Target is off screen')
            qmp(proc, 'input-send-event', events=[
                dict(type='abs', data=dict(axis=axis, value=int((pos+.5)*32768/size)))
                for axis, pos, size in [('x', x, width), ('y', y, height)]])
            time.sleep(.12)
            for down in (True, False):
                qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
                time.sleep(.15)
            return start

        s.shot('desktop')
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', tap(dp(68), dp(22)))
        s.shot('launcher')
        s.wait(r'P15_FRAME epoch=\d+ overlay=0 ', s.key('esc'))
        start = tap(width//2, height-dp(50))
        s.wait(r'P15_ACTION source=0 op=1 arg=1\b', start)
        s.wait('P11_READY key=notes ', start)
        x, y, w, h = map(int, s.wait(r'P14_COMMIT app=1 x=(\d+) y=(\d+) w=(\d+) h=(\d+)', start))
        if not (0 <= x < width and y >= dp(44) and w >= dp(320) and h >= dp(290)
                and x+w <= width and y+h <= height-dp(80)):
            raise RuntimeError(f'Bad Notes geometry {x},{y} {w}x{h}')
        tap(x+w//2, y+dp(150))
        s.wait(r'P28_NOTE saved=0 revision=\d+ verified=1', s.key('a'))
        s.shot('saved')
        path = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        fmt, size, top, data = path.read_bytes().split(b'\n', 3)
        if (fmt, size, top, len(data)) != (b'P6', f'{width} {height}'.encode(), b'255', width*height*3):
            raise RuntimeError('Wrong physical ramfb geometry')
        # The bottom right of the editor says Plain text / 纯文本. Avoid
        # the blinking caret, pointer and clock when checking locale changes.
        def crop(left, top, right, bottom):
            return b''.join(data[3*(width*j+left):3*(width*j+right)] for j in range(top, bottom))

        samples['status'].append(crop(x+w-dp(166), y+h-dp(36), x+w-dp(12), y+h-dp(12)))
        samples['title'].append(crop(x+dp(44), y-dp(40), x+dp(170), y-dp(4)))
        if s.log().count('P15_START attempt=') != 1 or s.log().count('P11_START key=notes\n') != 1:
            raise RuntimeError('Unexpected restart')
        print('PASS', args.output.name, 'ramfb, launcher, Esc, Dock, editor input and save', flush=True)

    for lang in ('en', 'zh'):
        args.output = args.base/f'{name}-{lang}'
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            disk = private_disk(args, work, size=(width, height))
            init = subprocess.check_output(['debugfs', '-R', 'cat /etc/init.rd', disk])
            (work/'init.rd').write_bytes(f'@export NSH_LANG={lang}\n'.encode()+init)
            subprocess.run(['debugfs', '-w', '-f', '-', disk], input='rm /etc/init.rd\nwrite init.rd /etc/init.rd\n',
                           cwd=work, text=True, check=True)
            boot_image(args, work, exercise, disk, snapshot=False)
    for label, pair in samples.items():
        if any(len(set(frame)) < 8 for frame in pair) or sum(a != b for a, b in zip(*pair)) < 100:
            raise RuntimeError(f'Missing or identical translated {label} label in {name}')
    print('PASS', name, 'translated title and status pixels', flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--image', type=Path, default=PORT/'system/root_aarch64_wayland.img')
    p.add_argument('--output', dest='base', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=40)
    p.add_argument('--mode', choices=[f'{w}x{h}' for w, h, _ in MODES])
    opts = p.parse_args()
    opts.inject = None
    for case in MODES:
        if not opts.mode or opts.mode == f'{case[0]}x{case[1]}':
            check(opts, case)
