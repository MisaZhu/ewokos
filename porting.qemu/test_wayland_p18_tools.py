"""Seat-only P18 menu, quick calculator and clipboard privacy on a private disk."""
from pathlib import Path
import secrets
import shutil
import sys
import tempfile
import time

from test_desktop import click, qmp, W, H
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat, arguments

sys.path.insert(0, str(PORT.parent/'system/xwin/apps/ewwayd/tests'))
from test_p8_lock import set_password


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def menu():
        s.wait('P18_TOOLS open', s.key('ctrl', 'alt', 'u'))

    def clips(count, paused, *keys):
        s.wait(f'P18_HISTORY count={count} paused={paused}', s.key(*keys))

    def line():
        time.sleep(.2)
        path = work/'line.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected dimensions')
        return b''.join(data[3*(W*y+740):3*(W*y+1100)] for y in range(424, 484))

    # Enter from the help header via a pointer, then use keyboard accelerators.
    s.wait('P17_ACTION help', s.key('alt', 'f1'))
    start = len(s.log())
    click(proc, (1570, 150))
    s.wait('P18_TOOLS open', start)
    s.shot('tools')
    s.wait('P18_CALC open', s.key('7'))
    s.key('2')
    s.key('0')
    reference = line()
    s.key('c')
    blank = line()
    s.key('2')
    s.key('shift', 'equal')
    s.key('3')
    s.key('shift', '8')
    s.key('6')
    s.key('ret')
    s.shot('quick')
    if reference == blank or reference != line():
        raise RuntimeError('Expected 2+3*6 to produce the same result as 20')
    s.wait('P18_CALC copied', s.key('ctrl', 'c'))
    clips(1, 0, 'alt', 'v')
    clips(1, 1, 'p')
    s.key('esc')
    menu()
    s.wait('P18_CALC open', s.key('7'))
    s.key('4')
    s.wait('P18_CALC copied', s.key('ctrl', 'c'))
    clips(1, 1, 'alt', 'v')
    clips(1, 0, 'p')
    s.key('esc')
    menu()
    s.wait('P18_CALC open', s.key('7'))
    s.wait('P18_CALC copied', s.key('ctrl', 'c'))
    clips(2, 0, 'alt', 'v')
    s.shot('history')
    s.wait('P18_HISTORY selected', s.key('2'))
    clips(2, 0, 'alt', 'v')
    clips(0, 0, 'c')
    s.key('esc')
    menu()
    s.wait('P15_OVERLAY module=64', s.key('9'))
    s.shot('notifications')
    s.key('esc')
    menu()
    s.wait('P18_CALC open', s.key('7'))
    s.wait('P18_CALC copied', s.key('ctrl', 'c'))
    clips(1, 0, 'alt', 'v')
    s.wait('WL_LOCKED', s.key('ctrl', 'alt', 'l'))
    s.key('alt', 'v')
    s.key('ctrl', 'alt', 'u')
    for ch in password:
        s.key(ch)
    s.wait('WL_UNLOCKED', s.key('ret'))
    time.sleep(.4)
    clips(0, 0, 'alt', 'v')
    if password in s.log() or 'P18_' in s.log().split('WL_LOCKED')[1].split('WL_UNLOCKED')[0]:
        raise RuntimeError('Tools exposed on lock screen')
    print('PASS P18 help → tools, arithmetic pixels, history pause/resume/select/clear, notices and lock isolation')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        password = ''.join(secrets.choice('qwertyuiop') for _ in range(7))
        set_password(args.root, password)
        boot(args, work, exercise)
