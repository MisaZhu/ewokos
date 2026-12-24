"""Touch-only P17 workflow and application/lock isolation on a private disk.

Requires an EW_P7_INJECT=yes compositor passed via --inject. No QMP keyboard
or pointer events are sent. Coordinates below are dp in a 1280x720 viewport.
"""
import argparse
import json
from pathlib import Path
import re
import secrets
import shutil
import struct
import sys
import tempfile
import time

from test_desktop import qmp
from test_wayland_native import PORT, boot

sys.path.insert(0, str(PORT.parent/'system/xwin/apps/ewwayd/tests'))
from test_p8_lock import set_password


def replay(root):
    data = bytearray()

    def frame(ms, *points):
        data.extend(struct.pack('<3H', 0x8000, len(points), ms))
        for slot, phase, x, y in points:
            data.extend(struct.pack('<3H', 0x8000 | phase << 8 | slot, 2*x, 2*y))

    def tap(x, y, pause=450, hold=80):
        frame(pause, (0, 1, x, y))
        frame(hold, (0, 3, x, y))

    def drag(x, y, dx, dy, pause=500):
        frame(pause, (0, 1, x, y))
        frame(100, (0, 2, x+dx//2, y+dy//2))
        frame(100, (0, 2, x+dx, y+dy))
        frame(90, (0, 3, x+dx, y+dy))

    def triple(dx, dy, pause=700):
        # A staggered start must cancel the application's first finger.
        frame(pause, (0, 1, 230, 300))
        frame(40, (1, 1, 280, 300), (2, 1, 330, 300))
        for phase in (2, 3):
            frame(100, *((i, phase, 230+i*50+dx, 300+dy) for i in range(3)))

    tap(500, 670, 2200)  # Dock terminal, duplicate request while launching
    tap(500, 670, 95)
    tap(220, 70, 2600, 830)  # title menu, dismiss outside
    tap(950, 420)
    tap(500, 670, 800)  # stable reactivation after the title-menu barrier
    tap(280, 300, 500, 850)  # P7 application long press
    frame(400, (0, 1, 240, 300), (1, 1, 330, 300))
    frame(110, (0, 2, 200, 240), (1, 2, 370, 240))
    frame(100, (0, 3, 200, 240), (1, 3, 370, 240))
    triple(-12, 5)  # cancel without switching
    tap(170, 22)
    tap(906, 570, 800)  # launcher, page two
    tap(575, 308, 600)  # Editor
    tap(945, 315, 2600)
    tap(1205, 22)
    # OSK on the left of the right tile, commit the first ni candidate.
    tap(44, 682)
    tap(416, 630)
    tap(478, 526)
    tap(144, 419)
    tap(44, 682)
    tap(602, 682)
    drag(640, 340, 72, 0, 650)
    tap(465, 670, 900, 810)  # long press Terminal, now six icons
    tap(465, 624, 550)  # New window
    triple(-110, 0, 2700)
    triple(110, 0)
    triple(0, -110)
    tap(1210, 70, 850)  # close Overview
    drag(120, 5, 0, 110)
    tap(1228, 82, 800)
    drag(645, 716, 0, -120)
    triple(0, 110)
    drag(1100, 6, 0, 120, 900)
    tap(960, 360, 900)  # Sleep
    tap(500, 670, 1400)  # wake only
    drag(1100, 6, 0, 120, 2100)
    tap(1160, 360, 900)  # Lock
    triple(-110, 0, 1300)
    drag(1100, 6, 0, 120)
    tap(22, 22)
    # One-use test credential. Only the private /etc/passwd is modified.
    letters = 'qwertyuiop'
    pwd = ''.join(secrets.choice(letters) for _ in range(7))
    set_password(root, pwd)
    for ch in pwd:
        tap(292+58*letters.index(ch), 376, 220)
    tap(930, 526)
    drag(640, 717, 0, -110, 1900)
    (root/'etc/wayland-touch.bin').write_bytes(data)
    (root/'etc/wayland-touch-boot').touch()


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Missing QMP')
    qmp(proc, 'qmp_capabilities')
    deadline = time.monotonic()+timeout
    screenshots = [
        ('P17_MENU window=1', 'window-menu'), ('IME_MODE 1', 'keyboard'),
        ('P14_RATIO', 'resized'), ('P17_MENU window=0', 'app-menu'),
        ('P15_FRAME .* overlay=16 ', 'overview'), ('WL_LOCKED', 'locked'),
        ('WL_UNLOCKED', 'unlocked')]
    while time.monotonic() < deadline:
        text = (work/'serial.log').read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P11_FALLBACK|P15_(FAIL|RESTART|INVALID|NATIVE)|SHELL_EXEC_FAIL|'
                r'EWWAYD_REJECT|NSH_WL_DISCONNECT|WL_LOCK_DENIED|Error:', text):
            raise RuntimeError('Unexpected failure during replay')
        if 'WL_TOUCH_REPLAY_END' in text:
            break
        for pattern, name in list(screenshots):
            if re.search(pattern, text):
                time.sleep(.2)
                qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')
                screenshots.remove((pattern, name))
        time.sleep(.06)
    else:
        raise TimeoutError('Touch replay')

    def require(pattern, count=None):
        matches = re.findall(pattern, text)
        if not matches or (count is not None and len(matches) != count):
            raise RuntimeError(f'{pattern}: expected {count or "at least one"}, got {len(matches)}')
        return matches

    # The 95 ms tap can land while a stale Dock snapshot is prohibited.
    # Require an accepted reactivation after a distinct, visible barrier
    # and exactly one terminal before and after the explicit New request.
    dock = 'P15_ACTION source=0 op=1 arg=9\n'
    first, _, rest = text.partition('P17_MENU window=1 app=0')
    stable, _, new = rest.partition('P17_MENU_PICK app=9 row=2')
    if first.count(dock) not in (1, 2) or stable.count(dock) != 1 or dock in new:
        raise RuntimeError('Missing initial or stable Dock activation, or leaked wake tap')
    for marker in ('P11_START key=terminal\n', 'P11_READY key=terminal ', 'SHELL_WINDOW 8 1 '):
        if first.count(marker) != 1 or marker in stable or new.count(marker) != 1:
            raise RuntimeError(f'Terminal launch deduplication or explicit New failed: {marker}')
    require('P11_READY key=editor ', 1)
    require('P17_MENU window=1 app=0', 1)
    require('P17_MENU_PICK app=9 row=2', 1)
    for kind in (1, 2, 3):
        require(f'P17_APP_GESTURE kind={kind}')
    require('P17_TOUCH_CANCEL')
    require('IME_COMMIT', 1)
    require(r'P14_RATIO space=1 ratio=5[3-9]\d', 1)
    require('P14_SPACE space=2 move=0', 1)
    require('P14_SPACE space=1 move=0', 1)
    left = r'P14_TILE space=1 mode=3 app=9 x=0 y=184 w=(\d+) h=1080 hidden=0'
    before, after = text.split('P14_SPACE space=2 move=0')
    original = re.findall(left, before)
    returned = re.findall(left, after)
    if '1268' not in original or not returned or original[-1] != returned[0] or int(returned[0]) <= 1268:
        raise RuntimeError('Dragged terminal split was not preserved')
    for action in ('next', 'prev', 'overview', 'show-desktop', 'dock', 'control', 'notices'):
        require('P17_ACTION '+action+r'\b', 1 if action not in ('control', 'dock') else 2)
    for layer in (16, 32, 64):
        require(rf'P15_FRAME .* overlay={layer} ')
    require('WL_STANDBY heads=', 1)
    require('WL_RESUMED heads=', 1)
    require('WL_LOCKED', 1)
    require('WL_UNLOCKED', 1)
    locked = text.split('WL_LOCKED')[1].split('WL_UNLOCKED')[0]
    if re.search(r'P17_(TOUCH|ACTION|MENU)|P14_SPACE|SHELL_LAUNCH|P15_ACTION', locked):
        raise RuntimeError('Locked seat leaked a desktop action')
    print('PASS touch-only launch, tiling, resize, new terminal, workspaces, menus, '
          'Pinyin, gestures, app cancellation, sleep, wake and lock isolation')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--inject', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--timeout', type=int, default=75)
    p.add_argument('--hvf', action='store_true')
    args = p.parse_args()
    if b'wayland-touch-boot' not in args.inject.read_bytes() or not (args.root/'etc/wayland-p17').exists():
        p.error('Requires P17=yes and a separate EW_P7_INJECT=yes build')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        shutil.copy2(args.inject, args.root/'apps/ewwayd/ewwayd')
        replay(args.root)
        boot(args, work, scenario)
