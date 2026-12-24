"""P12 app routing, keypad and soft keyboard on an untouched guest snapshot.

Run once per selected --scale with the corresponding 100% text, touch and
large-controls image. Only the 200% profile additionally exercises Notes.
"""
import argparse
import json
from pathlib import Path
import re
import tempfile
import time

from test_desktop import H, W, qmp
from test_wayland_native import PORT, boot_image
from test_wayland_p11 import APPS, DOCK, P11_ENTRIES


def trial(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|EWWAYD_REJECT|'
                r'P11_PANEL .*accepted=0|P11_CACHE .*failed=1|(?:Syntax|Reference|Type)Error:|NSH_WL_(FAIL|ERROR)', text):
            raise RuntimeError(text[-1200:])
        return text

    def wait(pattern):
        end = time.monotonic()+timeout
        while time.monotonic() < end:
            match = re.search(pattern, log())
            if match:
                return match.groups()
            time.sleep(.06)
        raise TimeoutError(pattern)

    def dp(x):
        return (x*args.scale+99)//100

    def tap(x, y):
        qmp(proc, 'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis, value=int((p+.5)*32768/size)))
            for axis, p, size in [('x', x, W), ('y', y, H)]])
        time.sleep(.07)
        for down in [True, False]:
            qmp(proc, 'input-send-event', events=[dict(type='btn', data=dict(button='left', down=down))])
            time.sleep(.14)

    def capture(name):
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')

    def crop(x, y, w, h):
        path = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        magic, dims, limit, rgb = path.read_bytes().split(b'\n', 3)
        if (magic, dims, limit, len(rgb)) != (b'P6', b'2560 1440', b'255', W*H*3):
            raise RuntimeError('Unexpected guest framebuffer')
        return b''.join(rgb[3*(j*W+x):3*(j*W+x+w)] for j in range(y, y+h))

    checked = set()
    sizes = {'desktop': (900, 540), 'notes': (560, 400),
             'calc': (360, 428), 'palette': (360, 324)}

    def window(key):
        i = APPS.index(key)
        wait(fr'P11_READY key={key} ')
        wait(fr'P11_CACHE key={key} hits=[1-9]\d* misses=0 ')
        x,y,w,h = map(int, wait(fr'SHELL_WINDOW {i} 1 (\d+) (\d+) (\d+) (\d+)'))
        if (w, h) != tuple(map(dp, sizes.get(key, (720, 540)))):
            raise RuntimeError(f'{key} unexpected canvas {w}x{h}')
        if x<0 or y<dp(88) or x+w>W or y+h>H-dp(85):
            raise RuntimeError(f'{key} outside desktop')
        # Exclude the WM frame and resize grip. The pointer stays outside
        # this strip for Dock/menu launches. Wait for the actual first paint.
        end = time.monotonic()+timeout
        while True:
            rgb = crop(x+dp(5), y+dp(5), dp(220), dp(36))
            if len({rgb[j:j+3] for j in range(0,len(rgb),3)}) >= 8:
                break
            if time.monotonic() >= end:
                raise RuntimeError(f'{key} blank content')
            time.sleep(.1)
        capture(key)
        return x,y,w,h

    def close(key, rect):
        x,y,w,h = rect
        tap(x+w-dp(22), y-dp(22))
        i = APPS.index(key)
        wait(fr'SHELL_WINDOW {i} 0 ')
        if log().count(f'P11_START key={key}') != 1 or log().count(f'SHELL_WINDOW {i} 1 ') != 1:
            raise RuntimeError(f'Duplicate {key}')

        checked.add(key)
        wait(rf'(?:NSH_WL_CLOSE status=0[\s\S]*?){{{len(checked)}}}')
        print(f'PASS {key} {w}x{h}', flush=True)

    wait(f'WL_DPI scale={args.scale} font=100 touch=1 large=1')
    wait('SHELL_READY 2560x1440')
    top = (W-dp(72), dp(20))
    tap(*top)
    desktop = window('desktop')
    tile = desktop[0]+dp(310), desktop[1]+dp(130)
    tap(*tile)
    wait('P11_PANEL action=2 accepted=1')
    calc = window('calc')
    x,y,w,h = calc

    def keypad(keys):
        rows = ["789/", "456*", "123-", "0.d+", "C="]
        for k in keys:
            row = next(i for i, line in enumerate(rows) if k in line)
            col = rows[row].index(k)
            tap(x+dp(48+88*col if row<4 else 92+176*col), y+dp(122+52*row))
        return crop(x+dp(14), y+dp(45), dp(90), dp(38))

    # A different display is insufficient. Compare result pixels with a
    # literal 12 typed on the same keypad, excluding focus ring and cursor.
    one = keypad('1')
    expected = keypad('2')
    blank = keypad('C')
    expression = keypad('7+5')
    result = keypad('=')
    capture('result')
    if len({one, expected, blank, expression}) != 4 or result != expected:
        raise RuntimeError('7+5 did not match the literal 12')
    tap(*top)
    tap(*tile)
    wait(r'P11_PANEL action=2 accepted=1[\s\S]*P11_PANEL action=2 accepted=1')
    if keypad('') != expected:
        raise RuntimeError('Reactivation lost the result')
    close('calc', calc)
    close('desktop', desktop)
    if args.scale == 200:
        tap(W//2+dp(DOCK['notes']), H-dp(50))
        notes = window('notes')
        x,y,w,h = notes
        tap(x+dp(80), y+dp(145))

        def text():
            # Compare a glyph only, outside the insertion caret and overlay.
            return crop(x+dp(19), y+dp(110), dp(9), dp(26))

        def key(code):
            qmp(proc, 'send-key', keys=[dict(type='qcode', data=code)], **{'hold-time': 70})
            time.sleep(.3)

        key('q')
        physical = text()
        capture('hardware-q')
        key('backspace')
        if text() == physical:
            raise RuntimeError('Physical key did not edit Notes')
        tap(*top)
        capture('keyboard')
        tap(W//2-dp(324), H-dp(194))
        capture('soft-q')
        if text() != physical:
            raise RuntimeError('Software and physical q differ')
        tap(*top)
        close('notes', notes)
    if args.all_entries:
        for name in P11_ENTRIES:
            if name in checked:
                continue
            i = APPS.index(name)
            if f'P11_ENTRY {i} org.ewokos.{name}' not in log():
                raise RuntimeError(f'{name} missing from launcher')
            if name in DOCK:
                tap(W//2+dp(DOCK[name]), H-dp(50))
            else:
                tap(dp(94), dp(20))
                tap(dp(262 if i < 13 else 52), dp(490))
                tap(dp(128), dp(114+54*((i-7)%6)))
            close(name, window(name))
        if checked != set(P11_ENTRIES):
            raise RuntimeError('Missing entry')
    if log().count('NSH_WL_CLOSE status=0') != len(checked):
        raise RuntimeError('Abnormal client shutdown')
    print(f'PASS {args.scale}% NSH Desktop, 7+5=12, reactivation and close',
          'and keyboard equivalence' if args.scale == 200 else '')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    p.add_argument('--image', type=Path, default=PORT / 'system/root_aarch64_wayland.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=30)
    p.add_argument('--scale', type=int, choices=[100, 150, 200], default=200)
    p.add_argument('--all-entries', action='store_true', help='Also open and verify every other P11 app')
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(args, Path(tmp), trial, args.image)
