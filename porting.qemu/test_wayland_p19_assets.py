"""Verify guest registry dispatch, accent pixels and live plugin revocation."""
from pathlib import Path
import tempfile
import time

from test_desktop import H, W, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def image():
        path = work/'assets.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        rgb = path.read_bytes().split(b'\n', 3)[3]
        if len(rgb) != W*H*3:
            raise RuntimeError('Unexpected dimensions')
        return rgb

    def check_accent(color):
        deadline = time.monotonic()+5
        while time.monotonic() < deadline:
            # Selected workspace surface, away from both the plugin and its menu.
            bar = image()[:3*W*88]
            if bytes.fromhex(color)*12 in bar:
                return
            time.sleep(.1)
        raise RuntimeError(f'Accent {color} missing from active workspace')

    def row():
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        for k in 'notebook':
            s.key(k)
        time.sleep(.35)
        rgb = image()
        return b''.join(rgb[3*(W*y+760):3*(W*y+1450)] for y in range(260, 350))

    def menu():
        s.wait('P19_MENU open', s.key('ctrl', 'alt', 'p'))

    def action(op, success=1):
        start = s.key(str(op))
        s.wait(f'P19_COMMAND op={op} ok={success}', start)
        return start

    check_accent('9ccfa6')
    empty = row()
    s.key('esc')
    menu()
    s.wait('P19_ASSETS app=1 theme=1', action(1))
    check_accent('935322')
    action(9)
    check_accent('9ccfa6')
    action(9)
    check_accent('935322')
    s.key('esc')
    if row() == empty:
        raise RuntimeError('Notebook registration missing')
    s.shot('notebook')
    start = s.key('ret')
    s.wait('P15_ACTION source=8 op=1 arg=1', start)
    s.wait('SHELL_WINDOW 0 1 ', start)
    s.wait('P11_READY key=notes ', start)
    s.shot('notes')
    menu()
    s.wait('P19_ASSETS app=0 theme=0', action(4))
    check_accent('9ccfa6')
    action(9, 0)
    s.wait('P19_ASSETS app=1 theme=1', action(3))
    check_accent('935322')
    s.wait('P19_ASSETS app=0 theme=0', action(5))
    check_accent('9ccfa6')
    action(9, 0)
    s.key('esc')
    if row() != empty:
        raise RuntimeError('Launcher did not restore no-match row')
    s.shot('uninstalled')
    if 'SHELL_WINDOW 0 0 ' in s.log():
        raise RuntimeError('Removing alias closed the application')
    s.key('esc')
    s.wait('SHELL_WINDOW 0 0 ', s.key('alt', 'f4'))
    print('PASS P19 Notebook launch, theme on/off, disable, re-enable and resource revocation')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        boot(args, Path(tmp), exercise)
