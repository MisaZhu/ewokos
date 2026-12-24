"""Verify retained 200% image previews and settings frames on a private disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import PORT, boot


APPS = 'notes calc counter palette gallery gomoku activity files terminal settings images editor calendar'.split()


def scenario(proc, work, _, timeout):
    assert 'QMP' in json.loads(proc.stdout.readline())
    qmp(proc, 'qmp_capabilities')
    start = 0

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline and proc.poll() is None:
            data = (work / 'serial.log').read_text(errors='replace')[start:]
            if re.search('panic|P11_FALLBACK|NSH_WL_DISCONNECT|Error:|SHELL_(EXEC|FORK)_FAIL', data):
                raise RuntimeError(data[-800:])
            m = re.search(pattern, data)
            if m:
                return m.groups()
            time.sleep(0.1)
        raise TimeoutError(pattern)

    def hit(a, b):
        click(proc, (x + a, y + b))
        time.sleep(0.25)

    def shot(name):
        time.sleep(0.6)
        qmp(proc, 'screendump', filename=str(work / (name + '.png')), format='png')
        print(name, x, y, w, h, flush=True)

    def crop(a, b, width, height):
        path = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        magic, dims, maximum, data = path.read_bytes().split(b'\n', 3)
        assert (magic, dims, maximum) == (b'P6', f'{W} {H}'.encode(), b'255')
        return b''.join(data[3*(row*W+x+a):3*(row*W+x+a+width)]
                        for row in range(y+b, y+b+height))

    wait('SHELL_READY 2560x1440')
    for key in ('images','settings'):
        idx = APPS.index(key)
        start = len((work / 'serial.log').read_text(errors='replace'))
        click(proc, (188, 40))
        wait('SHELL_MENU 1')
        click(proc, (524, 980))
        wait('SHELL_PAGE 2')
        click(proc, (256, 228 + (idx-7)*108))
        wait('P11_READY key=' + key)
        x, y, w, h = map(int, wait(f'SHELL_WINDOW {idx} 1 (\\d+) (\\d+) (\\d+) (\\d+)'))
        shot(key)
        if key=='images':
            hit(290, 290)
            shot('opened')
            before=crop(220,370,820,380)
            hit(208,132)
            shot('zoom')
            after=crop(220,370,820,380)
            assert before!=after, 'zoom did not repaint'
            assert crop(100,310,1,1)==crop(8,8,1,1), 'stale margins'
            hit(95,130)
            shot('list')
            assert after!=crop(220,370,820,380), 'preview not dismissed'
        else:
            time.sleep(2)
        hit(w-44,-44)
        wait(f'SHELL_WINDOW {idx} 0 ')
        submitted, partial, retries = map(int, wait(
            fr'P11_RENDER key={key} submitted=(\d+) partial=(\d+) retries=(\d+)'))
        skipped, draws, reused = map(int, wait(
            fr'P12_PAINT key={key} skipped=(\d+) preview_draws=(\d+) preview_reused=(\d+)'))
        assert submitted > partial > 0, 'missing initial or partial frame'
        if key == 'images':
            assert draws >= 2, 'missing preview or zoom'
        else:
            assert skipped > 0 and not draws, 'empty retained frame submitted'
        print('PASS', key, dict(submitted=submitted, partial=partial, retries=retries,
                               skipped=skipped, draws=draws, reused=reused))


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions must be enabled')
    p = argparse.ArgumentParser()
    p.add_argument('--root', type=Path, default=PORT / 'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=45)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / 'root')
        home = args.root / 'home/misa'
        home.mkdir(parents=True, exist_ok=True)
        if any(home.iterdir()):
            p.error('Expected a clean P12 guest home for the fixture')
        shutil.copy2(args.root / 'usr/system/images/wallpapers/ewok-endor.png', home / 'wall.png')
        boot(args, work, scenario)
