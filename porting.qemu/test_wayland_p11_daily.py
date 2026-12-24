"""Real pointer and keyboard interaction with P11 applications.

Requires the default English 2560x1440 P11 QEMU profile, a fresh guest
home and the bundled fonts. A wallpaper fixture and test documents are
created only on temporary copies. Run with --output DIR for PNGs and logs.
"""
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

DAILY = "images settings files terminal notes calc calendar editor".split()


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

    def type_keys(*keys):
        for k in keys:
            qmp(proc, 'send-key', keys=[dict(type='qcode', data=k)], **{'hold-time': 60})
            time.sleep(0.2)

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
    for key in args.apps:
        idx = APPS.index(key)
        start = len((work / 'serial.log').read_text(errors='replace'))
        if idx < 2:
            click(proc, (W // 2 + (-35 if not idx else 35), H - 50))
        else:
            click(proc, (94, 20))
            wait('SHELL_MENU 1')
            click(proc, (262, 490))
            wait('SHELL_PAGE 2')
            click(proc, (128, 114 + (idx - 7) * 54))
        wait('P11_READY key=' + key)
        x, y, w, h = map(int, wait(f'SHELL_WINDOW {idx} 1 (\\d+) (\\d+) (\\d+) (\\d+)'))
        shot(key)
        if key == 'notes':
            before = crop(20, 100, 42, 19)
            hit(60, 144)
            type_keys('a', 'b', 'c')
            shot('text')
            assert before != crop(20, 100, 42, 19), 'text'
        if key == 'calc':
            before = crop(14, 44, 42, 45)
            hit(46, 125)
            shot('digit')
            assert before != crop(14, 44, 42, 45), 'digit'
        if key == 'terminal':
            before = crop(22, 128, 18, 16)
            hit(110, 480)
            type_keys('e', 'c', 'h', 'o', 'spc', 'o', 'k', 'ret')
            shot('echo')
            # Compare the output glyphs 'ok' with the actual command argument.
            assert before != crop(22, 128, 18, 16) == crop(310, 104, 18, 16), 'echo'
        if key == 'settings':
            before = crop(4, 4, 1, 1)
            time.sleep(2)
            hit(670, 78)
            time.sleep(2)
            shot('dark')
            assert before != crop(4, 4, 1, 1), 'dark'
            hit(355, 240)
            time.sleep(2)
            shot('restored')
            assert before == crop(4, 4, 1, 1), 'restore'
        if key == 'files':
            hit(258, 64)
            shot('new')
            hit(124, 96)
            type_keys('a', 'b', 'c', 'ret')
            shot('editor-new')
            blank = crop(20, 128, 12, 18)
            hit(82, 170)
            type_keys('h', 'i')
            shot('typing')
            # Compare glyphs only, excluding the caret and focus border.
            typed = crop(20, 128, 12, 18)
            assert blank != typed, 'typing'
            hit(170, 64)
            wait('DAILY_SAVED verified=1[\\s\\S]*DAILY_SAVED verified=1')
            shot('saved')
            hit(47, 64)
            hit(148, 140)
            shot('reopen')
            assert typed == crop(20, 128, 12, 18), 'reopen'
        if key == 'images':
            hit(148, 140 + (45 if 'files' in args.apps[:args.apps.index(key)] else 0))
            shot('opened')
            before = crop(100, 185, 450, 180)
            hit(103, 64)
            shot('zoom')
            assert before != crop(100, 185, 450, 180), 'zoom'
            assert crop(50, 155, 1, 1) == crop(4, 4, 1, 1), 'stale preview'
        if key == 'calendar':
            before = crop(50, 46, 124, 40)
            hit(692, 66)
            shot('next')
            assert before != crop(50, 46, 124, 40), 'next month'
        hit(w - 12, -12)
        wait(f'SHELL_WINDOW {idx} 0 ')
        time.sleep(0.4)
    print('PASS P11 daily', *args.apps)


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Assertions must be enabled')
    p = argparse.ArgumentParser()
    p.add_argument('--root', type=Path, default=PORT / 'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=45)
    p.add_argument('--apps', nargs='+', default=DAILY, choices=DAILY)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / 'root')
        home = args.root / 'home/misa'
        home.mkdir(parents=True, exist_ok=True)
        if any(home.iterdir()):
            p.error('Expected a clean P11 guest home for the fixture')
        shutil.copy2(args.root / 'usr/system/images/wallpapers/ewok-endor.png', home / 'wall.png')
        boot(args, work, scenario)
