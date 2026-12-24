"""Check P14 visibility, focus, tab and floating layer transitions on a private disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from test_desktop import button, qmp
from test_wayland_native import PORT, boot_image


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Missing QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|EWWAYD_REJECT', text):
            raise RuntimeError(text[-1000:])
        return text

    def wait(pattern, offset=0):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            match = re.search(pattern, log()[offset:])
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def key(*codes):
        start = len(log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.22)
        return start

    def tap(x, y):
        start = len(log())
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, width), ('y', y, height)]])
        time.sleep(.12)
        button(proc, True)
        button(proc, False)
        return start

    def launch(row, name):
        tap(188, 40)
        tap(524, 980)
        offset = tap(240, 228+108*row)
        wait(f'P11_READY key={name} |SHELL_RESTORE {7+row}', offset)

    def pixel(name, x, y, expected):
        path = work / 'frame.ppm'
        end = time.monotonic()+5
        while time.monotonic() < end:
            time.sleep(.15)
            qmp(proc, 'screendump', filename=str(path), format='ppm')
            data = path.read_bytes().split(b'\n', 3)[3]
            i = (y*width+x)*3
            color = data[i:i+3].hex()
            if color == expected:
                qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')
                return
        raise RuntimeError(f'{name} at {x},{y} got {color} expected {expected}')

    width, height = map(int, wait(r'SHELL_READY (\d+)x(\d+)'))
    wait('WL_DPI scale=200 ')
    if args.row:
        wait('P14_SPACE space=2 ', key('alt', '2'))
        wait('P11_READY key=notes ', key('f2'))
        launch(0, 'files')
        start = len(log())
        launch(1, 'terminal')
        edge = 0
        for app, minimum in ((1, 640), (8, 720), (9, 720)):
            x, y, w, h, hidden = map(int, wait(
                rf'P14_TILE space=2 mode=3 app={app} x=(\d+) y=(\d+) w=(\d+) h=(\d+) hidden=(\d+)', start))
            if hidden or x != edge or w < minimum or y != 184 or y+h != height-176:
                raise RuntimeError(f'Unexpected short-screen split for app {app}: {x,y,w,h,hidden}')
            edge = x+w+24
            wait(f'P14_COMMIT app={app} x={x} y={y} w={w} h={h}', start)
            pixel(f'column-{app}', x+10, y-20, '243552' if app==9 else '48556b')
        if edge-24 != width:
            raise RuntimeError('Columns did not fill the output')
        print('PASS three live columns at 1120 x 512 dp')
        return

    if args.group:
        wait('P14_SPACE space=3 ', key('alt', '3'))
        wait('P11_READY key=notes ', key('f2'))
        launch(0, 'files')
        wait('P14_TILE space=3 mode=1 app=1 .*hidden=1')
        wait('P14_FOCUS app=1 swap=0', tap(48, 140))
        wait('P14_FOCUS app=8 swap=0', tap(48, 140))
        wait('P14_TILE space=3 mode=1 app=1 .*hidden=0', key('alt', 'f9'))
        offset = len(log())
        launch(0, 'files')
        wait('SHELL_RESTORE 7', offset)
        print('PASS tab selection and minimize/restore')
        return

    wait('P14_SPACE space=4 ', key('alt', '4'))
    wait('P11_READY key=notes ', key('f2'))
    launch(0, 'files')
    launch(1, 'terminal')
    wait('P14_TILE space=4 mode=2 app=1 .*hidden=1')
    wait('P14_TILE space=4 mode=2 app=1 .*hidden=0', key('f2'))
    wait('P14_SPACE space=1 ', key('alt', '1'))
    wait('P14_SPACE space=4 ', key('alt', '4'))
    wait('P14_MAX app=1 active=1', key('alt', 'f10'))
    wait('P14_MAX app=1 active=0', key('alt', 'f10'))
    wait('P14_TILE space=4 mode=2 app=9 .*hidden=0', key('alt', 'f9'))
    wait('SHELL_RESTORE 0', key('f2'))
    wait('P14_RENDER key=notes w=1120 h=800', key('alt', 't'))
    wait('P14_RENDER key=notes w=1268 h=1080', key('alt', 't'))
    wait('P14_MODE space=4 mode=3', key('alt', 'l'))
    x, y, w, _ = map(int, wait(r'SHELL_WINDOW 1 1 (\d+) (\d+) (\d+) (\d+)', key('f3')))
    pixel('float', x+12, y-20, '243552')
    key('f2')
    pixel('unfocused-float', x+12, y-20, '48556b')
    pixel('tile-active', 10, 140, '243552')
    start = tap(width//2, y-20)
    if 'P14_RATIO' in log()[start:]:
        raise RuntimeError('The covered divider intercepted a floating title tap')
    pixel('refocused-float', x+12, y-20, '243552')
    wait('SHELL_WINDOW 1 0 ', tap(x+w-44, y-44))
    if log().count('P11_START key=notes') != 1:
        raise RuntimeError('Notes was relaunched')
    print('PASS hidden column recovery, workspace focus, minimize, detach, rejoin and floating hit order')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--image', type=Path, default=PORT/'system/root_aarch64_wayland.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--server', type=Path)
    screen = p.add_mutually_exclusive_group()
    screen.add_argument('--group', action='store_true')
    screen.add_argument('--row', action='store_true')
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=25)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / 'test.img'
        shutil.copyfile(args.image, disk)
        commands = []
        if args.server:
            shutil.copyfile(args.server, work/'server')
            commands += ['rm /apps/ewwayd/ewwayd', 'write server /apps/ewwayd/ewwayd',
                         'set_inode_field /apps/ewwayd/ewwayd mode 0100755']
        if args.group or args.row:
            width, height = (1280, 1200) if args.group else (2240, 1024)
            config = json.loads(subprocess.check_output(['debugfs', '-R', 'cat /etc/display.json', disk]))
            (work/'display').write_text(json.dumps({**config, 'width': width, 'height': height}))
            commands += ['rm /etc/display.json', 'write display /etc/display.json']
        if commands:
            subprocess.run(['debugfs', '-w', '-f', '-', disk], cwd=work, text=True,
                           input='\n'.join(commands)+'\n', check=True)
        boot_image(args, work, scenario, disk, snapshot=False)
