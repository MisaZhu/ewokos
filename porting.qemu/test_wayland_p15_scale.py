"""P15 QMP pointer at each display scale. Reuse P14's private display + DPI disk."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_desktop import qmp
from test_wayland_native import PORT, boot_image
import test_wayland_p14 as p14


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    width, height = p14.W, p14.H
    w, h = ((n*100+args.scale-1)//args.scale for n in (width, height))

    def log():
        data = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P15_(RESTART|INVALID|REJECT|NATIVE|JS_ERROR)|SHELL_EXEC_FAIL|'
                r'EWWAYD_REJECT|NSH_WL_DISCONNECT|P11_FALLBACK', data):
            raise RuntimeError('Unexpected guest or resident failure')
        return data

    def wait(pattern, start=0):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            if re.search(pattern, log()[start:]):
                return
            time.sleep(.05)
        raise TimeoutError(pattern)

    def tap(x, y):
        start = len(log())
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=round(dp*args.scale*32767/(100*size))))
            for axis, dp, size in [('x', x, width), ('y', y, height)]])
        time.sleep(.10)
        for down in (True, False):
            qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
            time.sleep(.14)
        return start

    def frame(name):
        time.sleep(.18)
        qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')

    def search_tap(x, y):
        start = tap(x, y)
        wait('P15_ACTION source=8 op=27 ', start)
        wait(r'P15_FRAME epoch=\d+ overlay=8 ', start)

    wait(f'SHELL_READY {width}x{height}')
    wait(f'WL_DPI scale={args.scale} ')
    wait('P15_READY modules=255 ')
    frame('desktop')
    p17 = 'P17_INIT ' in log()
    if p17:
        if w < 976:
            # The guide and compact launcher have independent touch targets.
            help_x = 22
            wait('P17_ACTION help', tap(help_x, 22))
            frame('guide')
            tap(10, h//2)
        notes, calc = w//2, w//2+70
    else:
        notes, calc = w//2-35, w//2+35
    # The logo has the same 48dp target beside Help at every scale.
    wait(r'P15_FRAME epoch=\d+ overlay=8 ', tap(68, 22))
    def launcher(keys):
        cap = min(8, max(1, (h-44-126-keys)//52))
        y = 44 + max(0, (h-44-126-keys-52*cap)//2)
        return y, cap
    if h < 370:
        y, cap = launcher(0)
        for ch in 'calc':
            start = len(log())
            qmp(proc, 'send-key', keys=[dict(type='qcode', data=ch)], **{'hold-time': 70})
            wait(r'P15_FRAME epoch=\d+ overlay=8 ', start)
            time.sleep(.15)
    else:
        search_tap(w//2+206, launcher(0)[0]+32)
        frame('keyboard')
        y, cap = launcher(138)
        for ch in 'calc':
            row, letters = next((i, text) for i, text in enumerate(('qwertyuiop', 'asdfghjkl', 'zxcvbnm'))
                                if ch in text)
            search_tap(w//2+(letters.index(ch)-(len(letters)-1)/2)*54, y+72+52*cap+50+46*row+24)
    frame('filtered')
    start = tap(w//2-100, y+96)
    wait('P15_ACTION source=8 op=1 arg=2', start)
    wait('P11_READY key=calc ', start)
    if p17 and h <= 450:
        # A floating calculator used to place the last row under the Dock.
        # Compare actual text pixels after 1 + 1 = and an independent 2.
        wait(f'P14_RENDER key=calc w=720 h={2*(h-180)}', start)
        x, y = map(int, re.search(r'SHELL_WINDOW 1 1 (\d+) (\d+)', log()).groups())

        def display():
            time.sleep(.18)
            path = work/'calc.ppm'
            qmp(proc, 'screendump', filename=str(path), format='ppm')
            data = path.read_bytes().split(b'\n', 3)[3]
            return b''.join(data[3*(width*j+x+16):3*(width*j+x+180)] for j in range(y+16, y+62))

        def key(pos):
            tap(x/2+pos[0], y/2+pos[1])

        if h == 450:
            one, plus, equal, clear, two = (48,184), (224,239), (312,239), (322,74), (136,184)
        else:
            one, plus, equal, clear, two = (32,155), (269,155), (328,155), (269,61), (91,155)
        initial = display()
        key(one)
        key(plus)
        key(one)
        draft = display()
        key(equal)
        answer = display()
        frame('sum')
        key(clear)
        if display() != initial:
            raise RuntimeError('Clear did not restore the calculator')
        key(two)
        if answer == initial or answer == draft or display() != answer:
            raise RuntimeError('Last calculator row was not usable above the Dock')
    frame('calculator')
    start = tap(notes, h-50)
    wait('P15_ACTION source=0 op=1 arg=1', start)
    wait('P11_READY key=notes ', start)
    frame('notes')
    for _ in range(2):
        wait('P15_ACTION source=0 op=1 arg=2', tap(calc, h-50))
    frame('returned')
    for pattern in ('P15_START ', 'P15_READY ', 'P11_START key=calc\n', 'P11_START key=notes\n',
                    'SHELL_WINDOW 1 1 ', 'SHELL_WINDOW 0 1 '):
        if log().count(pattern) != 1:
            raise RuntimeError('Unexpected instance count for '+pattern)
    print(f'PASS {width}x{height} {args.scale}% resident, pointer search, launch, Dock and dedup', flush=True)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--image', type=Path, default=PORT/'system/root_aarch64_wayland.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--scale', type=int, choices=[100, 150, 200])
    parser.add_argument('--compact', action='store_true')
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=30)
    args = parser.parse_args()
    if args.compact and args.scale not in (None, 200):
        parser.error('--compact requires 200%')
    cases = [(1280, 900, 200)] if args.compact else [(2560, 1600, n) for n in (100, 150, 200)]
    if args.scale:
        cases = [case for case in cases if case[-1] == args.scale]
    elif not args.compact:
        cases.append((1280, 900, 200))
    if (args.compact or not args.scale) and subprocess.check_output(
            ['debugfs', '-R', 'cat /etc/wayland-p17', args.image], stderr=subprocess.DEVNULL) == b'1\n':
        cases.extend([(1200, 900, 200), (1280, 720, 200)])
    output = args.output
    args.inject = None
    for p14.W, p14.H, args.scale in cases:
        args.output = output/f'{p14.W}x{p14.H}-{args.scale}'
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)
            disk = p14.private_disk(args, work)
            boot_image(args, work, exercise, disk, snapshot=False)
