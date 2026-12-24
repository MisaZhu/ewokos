"""P17 interaction profiles and snap feedback, with two boots of a disposable guest."""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import W, H, move, qmp
from test_wayland_native import PORT, boot, boot_image


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|'
                r'P15_(INVALID|NATIVE|RESTART)|EWWAYD_REJECT|(?:Syntax|Reference|Type)Error:', text):
            raise RuntimeError('Unexpected renderer or guest error')
        return text

    def wait(pattern, start=0):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            match = re.search(pattern, log()[start:])
            if match:
                return match.groups()
            time.sleep(.06)
        raise TimeoutError(pattern)

    def key(*codes):
        start = len(log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.25)
        return start

    def button(down):
        qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
        time.sleep(.15)

    def shot(name):
        time.sleep(.3)
        qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')

    def dock():
        time.sleep(.35)
        frame = work/'dock.ppm'
        qmp(proc, 'screendump', filename=str(frame), format='ppm')
        rgb = frame.read_bytes().split(b'\n', 3)[3]
        if len(rgb) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        return b''.join(rgb[3*(row*W+900):3*(row*W+1660)] for row in range(H-145, H-55))

    wait('WL_DPI scale=200 ')
    wait('P15_READY modules=255 ')
    if work.name == 'restart':
        wait('P17_INIT mode=1 hidden=1')
        wait('P14_TILE space=1 mode=1 app=9 x=4 y=76 w=2552 h=1356', key('alt','ret'))
        wait('P14_COMMIT app=9 x=4 y=76 w=2552 h=1356')
        shot('titleless')
        path = work/'titleless.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        for x, y in [(2, 650), (2557, 650), (640, 74), (640, 1434)]:
            if data[3*(W*y+x):3*(W*y+x+1)].hex() != 'a7d9ae':
                raise RuntimeError(f'Missing focus frame around titleless window at {x},{y}')
        print('PASS desktop layout, full focus border and hidden tile titles after reboot')
        return

    wait('P17_INIT mode=0 hidden=0')
    wait('P14_TILE space=1 mode=3 app=9 x=4 y=184 w=2552 h=1080', key('alt','ret'))
    wait('P14_TILE space=1 mode=3 app=12 x=1290 y=184 w=1266 h=1080', key('alt','e'))
    wait('P14_RENDER key=editor w=1266 h=1080')
    shot('hybrid')
    start = key('ctrl','alt','t')
    wait('P17_MODE mode=2 bar=52 title=104 dock=1', start)
    wait('P14_RENDER key=editor w=1264 h=1024', start)
    start = key('alt','shift','ret')
    wait('P14_TILE space=1 mode=3 app=12 .*hidden=1', start)
    wait('P14_TILE space=1 mode=3 app=9 x=1292 y=216 w=1264 h=1024 hidden=0', start)
    shot('tablet')
    wait('SHELL_WINDOW 8 0 ', key('alt','f4'))
    start = key('ctrl','alt','d')
    wait('P17_MODE mode=1 bar=34 title=72 dock=0', start)
    wait('P14_RENDER key=editor w=1268 h=1284', start)
    wait('P14_RENDER key=editor w=1268 h=1356', key('ctrl','alt','b'))
    shot('desktop')
    before = dock()
    start = key('alt','b')
    wait('P17_DOCK show', start)
    exposed = dock()
    shot('dock')
    wait('P17_DOCK hide', start)
    if before == exposed or dock() != before:
        raise RuntimeError('Dock did not reveal and hide cleanly')
    print('PASS three interaction profiles, tablet tabs, hidden titles and timed Dock')

    wait('P17_MODE mode=0 bar=44 title=88 dock=1', key('ctrl','alt','h'))
    wait('P14_RENDER key=editor w=1266 h=1080', start)
    time.sleep(.4)
    start = len(log())
    move(proc, 1620, 140)
    button(True)
    move(proc, 1520, 240)
    move(proc, 4, 490)
    wait('P17_SNAP preview=3 x=4 w=1266', start)
    if 'P17_SNAP commit' in log()[start:]:
        raise RuntimeError('Premature snap')
    shot('preview')
    button(False)
    wait('P17_SNAP commit=3', start)
    wait('P14_TILE space=1 mode=3 app=12 x=4 y=184 w=1266 h=1080', start)
    wait('P14_TILE space=1 mode=3 app=9 x=1290 y=184 w=1266 h=1080', start)
    wait('P14_COMMIT app=12 x=4 y=184 w=1266 h=1080', start)
    shot('snapped')
    print('PASS drag from tiled title, preview and snap on release')
    wait('P17_MODE mode=1 bar=34 title=0 dock=0', key('ctrl','alt','d'))
    time.sleep(.7)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--timeout', type=int, default=35)
    args = parser.parse_args()
    if not (args.root/'etc/wayland-p17').exists():
        parser.error('Build with P17=yes')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        boot(args, work, exercise)
        second = work/'restart'
        second.mkdir()
        args.output /= 'restart'
        boot_image(args, second, exercise, work/'wayland.img')
