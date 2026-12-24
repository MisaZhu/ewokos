"""Check P12 physical chrome and window actions on a private 200% guest.
--inject accepts a test-only ewwayd built with EW_P7_INJECT=yes. Its replay
exercises three touch actions. Without it the entire test uses the QMP mouse.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import tempfile
import time

from test_desktop import H, W, qmp
from test_wayland_native import PORT, boot


def replay(root):
    events = bytearray()

    def tap(x, y, delay, hold=80):
        for act, wait in [(1, delay), (3, hold)]:
            events.extend(struct.pack('<6H', 0x8000, 1, wait, 0x8000 | act << 8 | 1, x, y))

    # Begins on initial focus. Allow the double-click to finish first.
    tap(W-254, 112, 3600, 800)   # Near left edge of minimise, outside old 24px control
    tap(620, 40, 1500)          # Overview
    tap(W//2, H//2, 1500)       # First card
    (root / 'etc/wayland-touch.bin').write_bytes(events)


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Missing QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    deadline = time.monotonic() + timeout

    def log():
        data = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_EXEC_FAIL|EWWAYD_REJECT|WL_NATIVE_FAILED', data):
            raise RuntimeError('Unexpected guest failure')
        return data

    def wait(marker):
        while time.monotonic() < deadline:
            match = re.search(marker, log())
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(marker)

    def tap(x, y, times=1):
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, W), ('y', y, H)]])
        time.sleep(.08)
        for _ in range(times):
            for state in (True, False):
                qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=state))])
                time.sleep(.08)

    def expect(name, samples, seconds=8):
        path = work / 'frame.ppm'
        end = min(deadline, time.monotonic()+seconds)
        while time.monotonic() < end:
            qmp(proc, 'screendump', filename=str(path), format='ppm')
            magic, dims, limit, buf = path.read_bytes().split(b'\n', 3)
            if (magic, dims, limit, len(buf)) != (b'P6', b'2560 1440', b'255', W*H*3):
                raise RuntimeError('Unexpected physical framebuffer')
            for x, y, target in samples:
                pos = 3*(y*W+x)
                pixel = buf[pos:pos+3].hex()
                if (pixel == target.lstrip('!')) == target.startswith('!'):
                    break
            else:
                qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')
                return
            time.sleep(.06)
        raise RuntimeError(f'{name} at {x},{y} got {pixel} expected {target}')

    wait('WL_DPI scale=200 font=100 touch=1 large=1')
    wait('SHELL_READY 2560x1440')
    bar = '152539'
    if (args.root/'etc/wayland-p15').is_file() and not (args.root/'home/misa/.ewwayd-native-shell').exists():
        wait('P15_READY modules=255 ')
        bar = '142238'
    expect('desktop', [(8, 87, bar), (8, 88, '!'+bar)])
    tap(W//2-70, H-100)
    x, y, w, h = map(int, wait(r'SHELL_WINDOW 0 1 (\d+) (\d+) (\d+) (\d+)'))
    wait('P11_READY key=notes ')
    normal = [(x+8, y-89, '!243552'), (x+8, y-88, '243552'),
              (x+8, y-1, '243552'), (x+w-60, y-44, 'c94c51')]
    maximized = [(8, 96, '243552'), (8, 183, '243552'), (W-60, 140, 'c94c51')]
    expect('normal', normal)
    tap(x+120, y-40, 2)
    expect('maximized', maximized)
    if args.inject:
        expect('pressed', [(W-221, 135, '2879da')])
    else:
        tap(W-254, 112)
    expect('minimized', [(8, 140, '!243552'), (W-60, 140, '!c94c51')])
    if not args.inject:
        tap(620, 40)
    expect('overview', [(10, 140, '122138')])
    if args.inject:
        wait('WL_TOUCH_REPLAY_END')
    else:
        tap(W//2, H//2)
    expect('restored', maximized)
    tap(W-165, 110)
    expect('normal-again', normal)
    tap(x+w-80, y-80)
    wait('SHELL_WINDOW 0 0 ')
    wait('NSH_WL_CLOSE status=0')
    if log().count('P11_START key=notes') != 1:
        raise RuntimeError('Unexpected Notes instances')
    print('PASS 200% top bar, title, double-click, minimize, overview, restore, maximize button and close',
          'with touch replay' if args.inject else 'with pointer')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--root', type=Path, default=PORT / 'system/build_aarch64_wayland')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=90)
    p.add_argument('--inject', type=Path)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / 'root')
        if args.inject:
            shutil.copy2(args.inject, args.root / 'apps/ewwayd/ewwayd')
            replay(args.root)
        boot(args, work, scenario)
