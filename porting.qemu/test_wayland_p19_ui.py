"""Verify P19 hot switching by reading back the real NSH top bar."""
from pathlib import Path
import secrets
import shutil
import tempfile

from test_desktop import click, qmp, W, H
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments
from test_wayland_p18_tools import set_password


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def menu():
        s.wait('P19_MENU open', s.key('ctrl', 'alt', 'p'))

    def action(op):
        start = s.key(str(op))
        s.wait(f'P19_COMMAND op={op} ok=1', start)
        s.wait(r'P15_FRAME epoch=\d+ overlay=0 ', start)

    def bar(name):
        s.shot(name)
        path = work/'bar.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected guest display size')
        # Left half of the widget, avoiding the changing minute digits.
        return b''.join(data[3*(W*y+1090):3*(W*y+1270)] for y in range(20, 68))

    s.wait('P17_ACTION help', s.key('alt', 'f1'))
    s.shot('guide')
    start = len(s.log())
    click(proc, (1372, 150))
    s.wait('P19_MENU open', start)
    base = bar('empty')
    action(1)
    first = bar('installed')
    action(2)
    second = bar('updated')
    action(4)
    disabled = bar('disabled')
    action(3)
    enabled = bar('enabled')
    if first in (base, second) or second == disabled or second != enabled:
        raise RuntimeError('Unexpected bar after clock update or subscription change')
    if s.log().count('P15_START attempt=') != 1:
        raise RuntimeError('NSH restarted during reload')
    s.wait('WL_LOCKED', s.key('ctrl', 'alt', 'l'))
    s.key('ctrl', 'alt', 'p')
    s.key('5')
    s.key('backspace')
    for letter in password:
        s.key(letter)
    s.wait('WL_UNLOCKED', s.key('ret'))
    locked = s.log().split('WL_LOCKED')[1].split('WL_UNLOCKED')[0]
    if 'P19_' in locked or password in s.log():
        raise RuntimeError('Plugin interaction while locked')
    s.wait('P15_READY modules=255 ', s.log().index('WL_UNLOCKED'))
    menu()
    action(5)
    if bar('uninstalled') != disabled:
        raise RuntimeError('Unexpected bar after uninstall')
    s.key('esc')
    print('PASS Help and keyboard management, NSH bar pixels, hot update without restart, lock isolation, uninstall')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        password = ''.join(secrets.choice('qwertyuiop') for _ in range(7))
        set_password(args.root, password)
        boot(args, work, exercise)
