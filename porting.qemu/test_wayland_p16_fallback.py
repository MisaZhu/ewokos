"""Check 200% native fallback content and pointer targets on private P15 and P17+ disks."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from test_desktop import H, W, click, qmp
from test_wayland_native import PORT, boot


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')

    def wait(pattern):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            log = (work/'serial.log').read_text(errors='replace')
            if proc.poll() is not None or re.search(
                    r'panic|P11_START key=(notes|calc)|P15_(RESTART|NATIVE)|'
                    r'SHELL_(EXEC|FORK)_FAIL|EWWAYD_(REJECT|CLIENT_FAIL)', log):
                raise RuntimeError('Unexpected renderer or runtime failure')
            match = re.search(pattern, log)
            if match:
                return match.groups()
            time.sleep(.06)
        raise TimeoutError(pattern)

    def region(x, y, w, h):
        path = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440 guest')
        return b''.join(data[3*(row*W+x):3*(row*W+x+w)] for row in range(y, y+h))

    def launch(idx, app):
        # P17 pins Terminal before Counter, Notes and Calculator.
        click(proc, (W//2 + idx*140 - (0 if p17 else 70), H-100))
        wait('P16_NATIVE key='+app+' scale=200 ')
        wait('APP_READY '+app)
        wait('P16_APP key='+app+' ')
        rect = wait(rf'SHELL_WINDOW {idx} 1 (\d+) (\d+) (\d+) (\d+)')
        if p17 and app == 'notes':
            # Notes commits a second buffer after it is tiled. Calculator
            # stays floating. Never use the pre-tile buttons for a tiled app.
            rect = wait(r'P14_COMMIT app=1 x=(\d+) y=(\d+) w=(\d+) h=(\d+)')
        return map(int, rect)

    wait('WL_DPI scale=200 ')
    wait('P15_READY modules=255 ')
    p17 = 'P17_INIT ' in (work/'serial.log').read_text(errors='replace')
    time.sleep(.35)
    x, y, w, h = launch(0, 'notes')
    if w < 1000 or h < 720:
        raise RuntimeError(f'Unscaled Notes {w}x{h}')
    for ch in 'ewok':
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=ch)], **{'hold-time': 75})
        time.sleep(.2)
    click(proc, (x+w-230, y+50))
    wait('APP_COPY notes')
    before = region(x, y+110, w, 140)
    click(proc, (x+w-92, y+50))
    wait('APP_PASTE notes')
    after = region(x, y+110, w, 140)
    if sum(a != b for a, b in zip(before, after)) < 500:
        raise RuntimeError('Pasted text did not change the first line')
    qmp(proc, 'screendump', filename=str(work/'notes.png'), format='png')
    x, y, w, h = launch(1, 'calc')
    if w < 600 or h < 800:
        raise RuntimeError(f'Unscaled Calculator {w}x{h}')

    def press(keys):
        for key in keys:
            row, col = divmod('789/456*123-C0=+'.index(key), 4)
            click(proc, (x+24+(2*col+1)*(w-48)//8, y+220+(2*row+1)*(h-244)//8))
        return region(x, y+80, w, 112)

    expected = press('3')
    if press('C') == expected or press('1+2=') != expected:
        raise RuntimeError('Calculator did not render 1+2 as 3')
    wait('CALC_RESULT')
    qmp(proc, 'screendump', filename=str(work/'calc.png'), format='png')
    print('PASS 200% native Notes copy/paste and Calculator 1+2=3 via Dock and pointer')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=40)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        for app in ('notes', 'calc'):
            (args.root/f'apps/nsh/res/p11/{app}.tsx').unlink()
        boot(args, work, exercise)
