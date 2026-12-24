"""P14 tiled workspace and live NSH resize on two boots of a disposable image.

Run at each --scale. --inject selects an EW_P7_INJECT=yes test compositor
and a real touch replay in place of QMP pointer motion on the divider.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import subprocess
import tempfile
import time

from test_desktop import W, qmp
from test_wayland_native import PORT, boot_image
from test_wayland_p11 import APPS

MINIMUM = {'notes': (320, 200), 'files': (360, 220), 'terminal': (360, 200),
           'editor': (360, 220), 'settings': (420, 230)}
TILE = re.compile(r'P14_TILE space=(\d+) mode=(\d+) app=(\d+) x=(\d+) y=(\d+) '
                  r'w=(\d+) h=(\d+) hidden=(\d+)')
RENDER = re.compile(r'P14_RENDER key=(\w+) w=(\d+) h=(\d+)')


def private_disk(args, work, *, size=None):
    disk = work / 'p14.img'
    shutil.copyfile(args.image, disk)
    (work / 'dpi').write_text(f'DP1:{args.scale//50-1}111\n')
    profile = '/home/misa/.ewwayd-dpi-v1'
    display = '/etc/display.json'
    conf = json.loads(subprocess.check_output(['debugfs', '-R', 'cat '+display, disk]))
    width, height = size or (W, H)
    conf.update(width=width, height=height, rotate=0)
    (work / 'display').write_text(json.dumps(conf))
    commands = [f'rm {display}', f'write display {display}']
    if subprocess.check_output(['debugfs', '-R', 'stat '+profile, disk],
                               stderr=subprocess.DEVNULL):
        commands.append('rm '+profile)
    commands += [f'write dpi {profile}', f'set_inode_field {profile} uid 100',
                f'set_inode_field {profile} gid 100']
    if args.inject:
        if b'WL_TOUCH_REPLAY_END' not in args.inject.read_bytes():
            raise ValueError('Use the EW_P7_INJECT=yes test build for --inject')
        # Native replay starts on first focus. Wait for the second mapping.
        replay = bytearray()
        for phase, ms, x in [(1, 6500, width//2), (2, 70, width//2+45),
                             (2, 100, width//2+112), (3, 80, width//2+112)]:
            replay.extend(struct.pack('<6H', 0x8000, 1, ms, 0x8001 | phase << 8, x, height//2))
        (work / 'touch').write_bytes(replay)
        shutil.copyfile(args.inject, work / 'server')
        commands.extend(['rm /apps/ewwayd/ewwayd', 'write server /apps/ewwayd/ewwayd',
                         'set_inode_field /apps/ewwayd/ewwayd mode 0100755',
                         'write touch /etc/wayland-touch.bin'])
    subprocess.run(['debugfs', '-w', '-f', '-', disk], cwd=work, text=True,
                   input='\n'.join(commands)+'\n', check=True)
    return disk


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK|STDIO)_FAIL|'
                r'EWWAYD_(REJECT|CLIENT_FAIL)|NSH_WL_(FAIL|ERROR)|P11_CACHE .*failed=1', text):
            raise RuntimeError(text[-1300:])
        return text

    def wait(pattern, offset=0):
        end = time.monotonic()+timeout
        while time.monotonic() < end:
            match = re.search(pattern, log()[offset:])
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def dp(n):
        return (n*args.scale+99)//100

    def move(x, y):
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, W), ('y', y, H)]])
        time.sleep(.09)

    def button(down):
        qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
        time.sleep(.12)

    def tap(x, y):
        move(x, y)
        button(True)
        button(False)

    def key(*codes):
        start = len(log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.2)
        return start

    def shot(name):
        time.sleep(.25)
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')

    def crop(x, y, w, h):
        path = work / 'keys.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        magic, dims, limit, rgb = path.read_bytes().split(b'\n', 3)
        if (magic, dims, limit, len(rgb)) != (b'P6', f'{W} {H}'.encode(), b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        return b''.join(rgb[3*(j*W+x):3*(j*W+x+w)] for j in range(y, y+h))

    def layout(names, mode=3, space=2, offset=0):
        end = time.monotonic()+timeout
        while time.monotonic() < end:
            text = log()
            boxes = {}
            for row in TILE.findall(text[offset:]):
                ws, kind, app, x, y, w, h, hidden = map(int, row)
                if ws == space and kind == mode and app:
                    name = APPS[app-1]
                    if name in names:
                        boxes[name] = (x, y, w, h, hidden)
            sizes = {k: (int(w), int(h)) for k, w, h in RENDER.findall(text)}
            visible = {k: b[:4] for k, b in boxes.items() if not b[4]}
            if len(boxes) == len(names) and visible and all(
                    sizes.get(k) == b[2:] for k, b in visible.items()):
                break
            time.sleep(.08)
        else:
            raise TimeoutError(f'No matching client frames for {names}: {boxes}, sizes={sizes}')
        for k, (x, y, w, h) in visible.items():
            mw, mh = MINIMUM[k]
            if x < 0 or y < dp(88) or x+w > W or y+h > H-dp(85) or w < dp(mw) or h < dp(mh):
                raise RuntimeError(f'{k} invalid tile {visible[k]}')
            for other, (a, b, c, d) in visible.items():
                if k != other and x < a+c and a < x+w and y-dp(44) < b+d and b-dp(44) < y+h:
                    raise RuntimeError(f'Overlapping tiles {visible}')
        return visible

    def launch(name):
        start = len(log())
        if name == 'notes':
            tap(W//2-dp(35), H-dp(50))
        else:
            tap(dp(94), dp(20))
            tap(dp(262), dp(490))
            tap(dp(120), dp(114+54*(APPS.index(name)-7)))
        wait(f'P11_READY key={name} ', start)
        wait(f'P14_TILE space=2 mode={mode} app={APPS.index(name)+1} ', start)

    restart = work.name == 'restart'
    mode = 1 if restart else 3
    wait(f'WL_DPI scale={args.scale} font=100 touch=1 large=1')
    wait(f'SHELL_READY {W}x{H}')
    if restart:
        wait(r'P14_PREFS spaces=5 modes=0,1,1,2 ratio=\d+,\d+,')
    wait('P14_SPACE space=2 move=0', key('alt', '2'))
    names = list(MINIMUM)
    launch('notes')
    first = layout(names[:1], mode)
    if first['notes'][2] < W-dp(20):
        raise RuntimeError('First tile did not fill the output')
    launch('files')
    pair = layout(names[:2], mode)
    if len(pair) != 2:
        raise RuntimeError('Incomplete pair')
    if restart:
        if abs(pair['notes'][2] - args.saved_width) > 3:
            raise RuntimeError(f'Divider not restored: {pair}')
        if args.nested:
            for mode in (2, 3):
                wait(f'P14_MODE space=2 mode={mode}', key('alt', 'l'))
            launch('terminal')
            triple = layout(names[:3])
            if abs(triple['terminal'][1] - args.saved_y) > 3:
                raise RuntimeError(f'Secondary divider not restored: {triple}')
            print('PASS persisted secondary divider', triple, flush=True)
        shot('restored')
        print('PASS persisted layout and split ratio', pair, flush=True)
        return
    before_drag = len(log())
    if not args.inject:
        move(W//2, H//2)
        button(True)
        move(W//2+40, H//2)
        move(W//2+112, H//2)
        button(False)
    else:
        wait('WL_TOUCH_REPLAY_END')
    wait('P14_RATIO space=2 ratio=', before_drag)
    wait('P14_PREFS_SAVED', before_drag)
    adjusted = layout(names[:2], offset=before_drag)
    args.saved_width = adjusted['notes'][2]
    if args.saved_width < pair['notes'][2]+60:
        raise RuntimeError(f'Divider did not move: {adjusted}')
    shot('two')
    wait('P14_FOCUS app=1 swap=0', key('alt', 'h'))
    wait('P14_FOCUS app=1 swap=1', key('alt', 'shift', 'semicolon'))
    swapped = layout(names[:2])
    if swapped['notes'][0] <= swapped['files'][0]:
        raise RuntimeError(f'Windows did not exchange positions: {swapped}')
    offset = key('alt', 'f10')
    wait('P14_MAX app=1 active=1', offset)
    wait(f'P14_RENDER key=notes w={W} ', offset)
    shot('max')
    wait('P14_MAX app=1 active=0', key('alt', 'f10'))
    if layout(names[:2]) != swapped:
        raise RuntimeError('Maximize changed tile order or size')
    wait('P14_SPACE space=3 move=1', key('alt', 'shift', '3'))
    layout(['notes'], 1, 3)
    wait('P14_SPACE space=2 move=1', key('alt', 'shift', '2'))
    layout(names[:2])
    for n in (3, 4, 5):
        launch(names[n-1])
        visible = layout(names[:n])
        if n == 3 and args.nested:
            x, y, w, h = visible['notes']
            cx, cy = x+w//2, y+h+dp(6)
            offset = len(log())
            move(cx, cy)
            button(True)
            move(cx, cy+18)
            move(cx, cy+40)
            button(False)
            wait('P14_RATIO space=2 ratio=', offset)
            wait('P14_PREFS_SAVED', offset)
            visible = layout(names[:3], offset=offset)
            args.saved_y = visible['terminal'][1]
            if args.saved_y < cy+dp(50)+30 or visible['files'][2] != args.saved_width:
                raise RuntimeError(f'Secondary drag did not preserve primary split: {visible}')
        if n == 4 and args.scale == 200:
            x, y, w, h = visible['notes']
            tap(x+dp(70), y+dp(130))
            move(W-dp(72), dp(20))
            # The right half of the field must stay clear of keyboard keys.
            region = (x+w//2, y+dp(110), w//2-dp(20), dp(70))
            field = crop(*region)
            glyph = (x+dp(20), y+dp(64), dp(100), dp(24))
            placeholder = crop(*glyph)
            tap(W-dp(72), dp(20))
            shot('soft')
            if field != crop(*region):
                raise RuntimeError('Keyboard covers lower Notes tile')
            right = (x+w+1)//2
            key_width = min(72, (W//2-right-24)//10)
            tap(dp(right+(W//2-right)//2-5*key_width+key_width//2), H-dp(194))
            shot('soft-q')
            if placeholder == crop(*glyph):
                raise RuntimeError('Side keyboard did not type in Notes')
            tap(W-dp(72), dp(20))
        if n == 4 and len(visible) != 4:
            raise RuntimeError(f'Expected four panes: {visible}')
        if n == 5 and len(visible) >= 5:
            raise RuntimeError('Expected horizontal overflow')
        shot(str(n))
        print('PASS', n, 'apps', visible, flush=True)
    offset = key('alt', 'bracket_right')
    wait(r'P14_FOCUS app=\d+ swap=0', offset)
    if set(layout(names, offset=offset)) == set(visible):
        raise RuntimeError(f'Scrolling did not reveal a new tile: {visible}')
    shot('scroll')
    # Close from the visible strip, checking every merge through client frames.
    while names:
        tiles = layout(names)
        target = next(reversed(tiles))
        x, y, w, h = tiles[target]
        if args.scale == 200 and names == ['notes']:
            tap(dp(70), y+dp(140))
            offset = len(log())
            tap(W-dp(72), dp(20))
            inset = layout(names, offset=offset)['notes']
            if inset[1]+inset[3] > H-dp(362):
                raise RuntimeError(f'Keyboard covers single tile: {inset}')
            shot('soft-single')
            offset = len(log())
            tap(W-dp(72), dp(20))
            if layout(names, offset=offset) != tiles:
                raise RuntimeError('Keyboard changed layout')
        offset = len(log())
        tap(x+w-dp(22), y-dp(22))
        wait(f'SHELL_WINDOW {APPS.index(target)} 0 ', offset)
        names.remove(target)
        if names:
            wait('P14_TILE space=2 ', offset)
    for mode in [0, 1]:
        offset = key('alt', 'l')
        wait(f'P14_MODE space=2 mode={mode}', offset)
        wait('P14_PREFS_SAVED', offset)
    offset = key('alt', '5')
    wait('P14_SPACE space=5 move=0', offset)
    wait('P14_PREFS_SAVED', offset)
    time.sleep(.5)
    print(f'PASS {args.scale}% split, swap, maximize, move, scroll and five closes', flush=True)


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--inject', type=Path)
    p.add_argument('--nested', action='store_true', help='drag and restore a secondary divider')
    p.add_argument('--scale', type=int, choices=[100, 150, 200], default=200)
    p.add_argument('--height', type=int, choices=[1440, 1600], default=1440)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=30)
    args = p.parse_args()
    H = args.height
    with tempfile.TemporaryDirectory() as tmp:
        disk = private_disk(args, Path(tmp))
        for phase in ('first', 'restart'):
            work = Path(tmp) / phase
            work.mkdir()
            boot_image(argparse.Namespace(**{**vars(args), 'output': args.output / phase}),
                       work, exercise, disk, snapshot=False)
