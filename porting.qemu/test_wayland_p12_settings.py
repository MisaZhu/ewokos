"""P12 pending and active profiles across two boots of one private guest disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import H, W, click, qmp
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

    wait('WL_DPI ' + profile)
    wait('SHELL_READY 2560x1440')
    if first:
        click(proc, (188, 40))
        wait('SHELL_MENU 1')
        click(proc, (524, 980))
        wait('SHELL_PAGE 2')
        click(proc, (256, 444))
        wait('NSH_DPI ' + profile)
        wait('P11_READY key=settings ')
        x, y, w, h = map(int, wait(r'SHELL_WINDOW 9 1 (\d+) (\d+) (\d+) (\d+)'))
        print('Settings', x, y, w, h, flush=True)

        def hit(a, b):
            click(proc, (x+2*a, y+2*b))

        shot('settings')
        hit(165, 247)
        shot('display')
        hit(360, 108)
        hit(360, 188)
        hit(636, 240)
        hit(636, 292)
        shot('choices')
        hit(196, 384)
        shot('saved')
        wait('WL_DPI_SAVE requested=2200 active=3111 verified=1')
        click(proc, (x+w-44, y-44))
        wait('SHELL_WINDOW 9 0 ')
        offset = len(serial.read_text(errors='replace'))
    # A client launched immediately after saving still gets this session's DPI.
    s = 2 if first else 1.5
    click(proc, (int(W//2+35*s), int(H-50*s)))
    wait('NSH_DPI ' + profile)
    wait('P11_READY key=calc ')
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
