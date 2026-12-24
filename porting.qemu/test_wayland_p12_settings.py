"""P12 pending and active profiles across two boots of one private guest disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import click, qmp
from test_wayland_native import PORT, boot_image


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    offset = 0
    first = work.name == 'first'
    profile = 'scale=200 font=100 touch=1 large=1' if first else 'scale=150 font=110 touch=0 large=0'

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            data = serial.read_text(errors='replace')[offset:]
            if proc.poll() is not None or re.search(
                'panic|P11_FALLBACK|NSH_WL_DISCONNECT|Error:|SHELL_(EXEC|FORK)_FAIL', data
            ):
                raise RuntimeError(data[-800:])
            match = re.search(pattern, data)
            if match:
                return match.groups()
            time.sleep(.1)
        raise TimeoutError(pattern)

    def shot(name):
        time.sleep(.4)
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')

    def key(*codes):
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.22)

    def launch(name):
        key('alt', 'spc')
        wait(r'P15_FRAME epoch=\d+ overlay=8 ')
        for char in name:
            key(char)
        key('ret')
        wait('NSH_DPI ' + profile)
        wait(f'P11_READY key={name} ')

    wait('WL_DPI ' + profile)
    wait('SHELL_READY 2560x1440')
    wait('P15_READY modules=255 ')
    time.sleep(.4)
    if first:
        launch('settings')
        x, y, w, h = map(int, wait(r'P14_COMMIT app=10 x=(\d+) y=(\d+) w=(\d+) h=(\d+)'))
        print('Settings', x, y, w, h, flush=True)

        def hit(a, b):
            click(proc, (x+2*a, y+2*b))
            time.sleep(.25)

        shot('settings')
        hit(104, 138)
        shot('display')
        middle = (386+w//2-16)//2
        hit(middle, 157)
        hit(middle, 213)
        hit(550, 269)
        hit(550, 325)
        shot('choices')
        hit(w//2-58, 34)
        shot('saved')
        wait('WL_DPI_SAVE requested=2200 active=3111 verified=1')
        key('alt', 'f4')
        wait('SHELL_WINDOW 9 0 ')
        offset = len(serial.read_text(errors='replace'))
    # A client launched immediately after saving still gets this session's DPI.
    launch('calc')
    dims = wait(r'SHELL_WINDOW 1 1 \d+ \d+ (\d+) (\d+)')
    expected = (720, 856) if first else (540, 642)
    if tuple(map(int, dims)) != expected:
        raise RuntimeError(f'Unexpected calculator size {dims}, expected {expected}')
    shot('calc')
    print('PASS', work.name, profile, flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=45)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        disk = Path(tmp) / 'private.img'
        shutil.copyfile(args.image, disk)
        for phase in ['first', 'restart']:
            work = Path(tmp) / phase
            work.mkdir()
            boot_image(argparse.Namespace(**{**vars(args), 'output': args.output / phase}),
                       work, exercise, disk, snapshot=False)
