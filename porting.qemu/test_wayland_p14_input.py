"""Verify that a compact Notes selection survives a real float/tile cycle."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import PORT, boot_image


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|EWWAYD_REJECT|P11_CACHE .*failed=1|'
                r'(?:Syntax|Reference|Type)Error:|NSH_WL_(FAIL|ERROR)', text):
            raise RuntimeError(text[-1200:])
        return text

    def wait(pattern, start=0):
        until = time.monotonic()+timeout
        while time.monotonic() < until:
            match = re.search(pattern, log()[start:])
            if match:
                return tuple(map(int, match.groups()))
            time.sleep(.05)
        raise TimeoutError(pattern)

    def key(*codes):
        start = len(log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.23)
        return start

    def field(name):
        path = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        magic, dims, limit, rgb = path.read_bytes().split(b'\n', 3)
        if (magic, dims, limit, len(rgb)) != (b'P6', b'2560 1440', b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')
        return b''.join(rgb[3*(j*W+x+40):3*(j*W+x+320)] for j in range(y+128, y+176))

    wait('WL_DPI scale=200 font=100 touch=1 large=1')
    wait('SHELL_READY 2560x1440')
    wait('P14_SPACE space=2 move=0', key('alt', '2'))
    for index, app in enumerate(('files', 'terminal')):
        click(proc, (188,40))
        click(proc, (524,980))
        click(proc, (240,228+108*index))
        wait(f'P11_READY key={app} ')
    start = key('f2')
    wait('P11_READY key=notes ', start)
    x, y, w, h = wait(r'P14_TILE space=2 mode=3 app=1 x=(\d+) y=(\d+) w=(\d+) h=(\d+) hidden=0', start)
    if h >= 640:
        raise RuntimeError('Notes did not enter compact mode')
    tiled = f'P14_RENDER key=notes w={w} h={h}'
    wait(tiled, start)
    click(proc, (x+120, y+240))
    placeholder = field('empty')
    key('q')
    expected = field('single')
    for c in 'ab':
        key(c)
    before = field('before')
    if len({placeholder, expected, before}) != 3:
        raise RuntimeError('Typing did not update the Notes field')
    key('ctrl', 'a')
    wait('P14_RENDER key=notes w=1120 h=800', key('alt', 't'))
    start = key('alt', 't')
    wait(tiled, start)
    wait(f'P14_COMMIT app=1 x={x} y={y} w={w} h={h}', start)
    time.sleep(.45)
    if field('returned') != before:
        raise RuntimeError('Notes content changed across resize')
    key('q')
    if field('replaced') != expected:
        raise RuntimeError('Select-all did not survive resize')
    if log().count('P11_START key=notes') != 1:
        raise RuntimeError('Unexpected relaunch')
    print('PASS Notes text and select-all survive compact to floating to compact')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT/'system/root_aarch64_wayland.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=30)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args, Path(tmp), exercise, args.image, snapshot=True)
