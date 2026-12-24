"""P13 Desktop at 200%: shared pins, recent Dock and explicit Terminal windows.

Use an unmodified, opted-in P12 200% / P11 image. QEMU snapshot mode keeps
the pin changes and additional terminals local to this test.
"""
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
            r'P1[13]_PANEL .*accepted=0|(?:Syntax|Reference|Type)Error:|'
            r'NSH_WL_(FAIL|ERROR)|P13_PANEL (?:retry|native-fallback)', text):
            raise RuntimeError(text[-1400:])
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

    def tile_pixels():
        # Terminal is the first tile of the third row. Sample its text,
        # excluding the icon and the cursor parked by test_desktop.click.
        path = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        magic, dims, limit, rgb = path.read_bytes().split(b'\n', 3)
        if (magic, dims, limit, len(rgb)) != (b'P6', b'2560 1440', b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        left = x + 2*75
        return b''.join(rgb[3*(row*W+left):3*(row*W+left+240)]
                        for row in range(y+2*254, y+2*314))

    wait('WL_DPI scale=200 font=100 touch=1 large=1')
    wait('SHELL_READY 2560x1440')
    top = W-144, 40
    click(proc, top)
    wait('P11_READY key=desktop ')
    x, y, w, h = map(int, wait(r'SHELL_WINDOW 16 1 (\d+) (\d+) (\d+) (\d+)'))
    if (w, h) != (1800, 1080):
        raise RuntimeError(f'Unexpected Desktop geometry {w}x{h}')
    terminal = x+2*104, y+2*282
    manage = x+w-2*60, y+h-2*42
    pin = x+2*44, manage[1]

    def select():
        click(proc, manage)
        click(proc, terminal)

    # A stale snapshot would send the same pin verb twice. Require both the
    # compositor-side mutation and the client-side acknowledgment each time.
    for value, op in [(1, 4), (0, 5)]:
        select()
        click(proc, pin)
        wait(f'SHELL_PIN 8 {value}')
        wait(f'P13_PANEL op={op} app=9 accepted=1')
        capture('pinned' if value else 'unpinned')

    idle = tile_pixels()
    click(proc, terminal)
    wait('P11_PANEL action=9 accepted=1')
    wait('P11_READY key=terminal ')
    wait('SHELL_WINDOW 8 1 ')
    click(proc, top)
    single = tile_pixels()
    capture('one-window')

    select()
    capture('actions')
    click(proc, (x+2*132, manage[1]))
    wait('P13_PANEL op=3 app=9 accepted=1')
    wait('P11_READY key=terminal ', 2)
    wait('SHELL_WINDOW 8 1 ', 2)
    click(proc, top)
    double = tile_pixels()
    capture('two-windows')
    if len({idle, single, double}) != 3:
        raise RuntimeError('Terminal tile did not reflect the changed window count')
    click(proc, (x+2*80, manage[1]))
    wait('P11_PANEL action=9 accepted=1', 2)
    if log().count('SHELL_LAUNCH 8') != 2 or log().count('P11_START key=terminal') != 2:
        raise RuntimeError('Recent Dock launched an extra Terminal')
    if log().count('P11_START key=desktop') != 1:
        raise RuntimeError('Desktop was relaunched')
    print('PASS 200% Desktop pin, unpin, two Terminal windows, status refresh and recent activation')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=45)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args, Path(tmp), panel, args.image)
