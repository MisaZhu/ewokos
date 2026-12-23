"""Verify Desktop routing, settings, Dock and reactivation on a P11 snapshot."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import H, W, click, qmp
from test_wayland_native import PORT, boot_image


def panel(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
            r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|'
            r'P11_PANEL .*accepted=0|(?:Syntax|Reference|Type)Error:|NSH_WL_(FAIL|ERROR)', text):
            raise RuntimeError('Desktop runtime failure')
        return text

    def wait(pattern, count=1):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            matches = re.findall(pattern, log())
            if len(matches) >= count:
                return matches[-1]
            time.sleep(.05)
        raise TimeoutError(pattern)

    def capture(name):
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')

    def check_theme(rgb):
        # Sample inside the TSX content, outside the title bar and cursor.
        target = work / 'theme.ppm'
        qmp(proc, 'screendump', filename=str(target), format='ppm')
        magic, dims, maxval, buf = target.read_bytes().split(b'\n', 3)
        if (magic, dims, maxval, len(buf)) != (b'P6', b'2560 1440', b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        color = bytes.fromhex(rgb)
        if sum(buf[3*(row*W+x):3*(row*W+x+w)].count(color) for row in range(y, y+h)) < w*h//10:
            raise RuntimeError('Desktop background did not switch to ' + rgb)

    top = (W-72, 20)
    wait('SHELL_READY 2560x1440')
    click(proc, top)
    wait('P11_READY key=desktop ')
    x, y, w, h = map(int, wait(r'SHELL_WINDOW 16 1 (\d+) (\d+) (\d+) (\d+)'))
    capture('desktop')
    controls = (x+w-48, y+64)
    click(proc, controls)
    capture('controls')
    click(proc, (x+w-52, y+124))
    wait('SHELL_DARK 1')
    check_theme('111e31')
    capture('dark')
    click(proc, (x+w-122, y+124))
    wait('SHELL_DARK 0')
    check_theme('f2f5fa')
    click(proc, controls)
    click(proc, (x+92, y+125))
    wait('P11_PANEL action=1 accepted=1')
    wait('P11_READY key=notes ')
    nx, ny, nw, _ = map(int, wait(r'SHELL_WINDOW 0 1 (\d+) (\d+) (\d+) (\d+)'))
    capture('notes')
    click(proc, top)
    click(proc, (x+80, y+h-40))
    wait('P11_PANEL action=1 accepted=1', 2)
    click(proc, (nx+nw-12, ny-12))
    wait('SHELL_WINDOW 0 0 ')
    click(proc, (x+w-12, y-12))
    wait('SHELL_WINDOW 16 0 ')
    wait('NSH_WL_CLOSE status=0', 2)
    for idx, key in [(0, 'notes'), (16, 'desktop')]:
        if log().count(f'P11_START key={key}') != 1 or log().count(f'SHELL_WINDOW {idx} 1 ') != 1:
            raise RuntimeError('Duplicate ' + key)
    print('PASS Desktop theme round trip, app tile, recent Dock and single-instance activation')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=90)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args, Path(tmp), panel, args.image)
