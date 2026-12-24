"""P18 daily applications on a private, writable Wayland guest disk."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import qmp, W, H
from test_wayland_native import boot, PORT
from test_wayland_p17_keys import Seat


def build(sdk, work):
    source = PORT.parent / 'system/xwin/apps/nsh/tests/p18-pty.c'
    obj = work / 'guest.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk / 'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', work / 'root/bin/pt',
                    '-L', sdk / 'lib', '-lsocket', '--start-group', '-lewoksys', '-lc',
                    '-lgloss', '-lopenlibm', '--end-group'], check=True)


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def tap(x, y=126):
        start = len(s.log())
        qmp(proc, 'input-send-event', events=[
            {'type': 'abs', 'data': {'axis': axis, 'value': round(pos*32767/size)}}
            for axis, pos, size in (('x', 2*x, W), ('y', 2*y, H))])
        time.sleep(.1)
        for down in (True, False):
            qmp(proc, 'input-send-event', events=[
                {'type': 'btn', 'data': {'button': 'left', 'down': down}}])
            time.sleep(.1 if down else .4)
        return start

    def type_text(text):
        for c in text:
            s.key(c)

    def crop(x, y, w, h):
        path = work/'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        return b''.join(data[3*(j*W+2*x):3*(j*W+2*(x+w))] for j in range(2*y, 2*(y+h)))

    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    s.wait('P14_COMMIT app=12 x=4 y=184 w=2552')
    tap(120, 315)
    type_text('abc')
    s.key('ctrl', 'spc')
    type_text('zhong')
    s.key('spc')
    s.key('ctrl', 'spc')
    s.shot('editor')
    tap(322)  # Copy
    s.wait('P11_READY key=terminal ', s.key('alt', 'ret'))
    # The 633 × 540 dp tile has 8 dp side insets and 60 dp chrome.
    # Only the 10 × 22 dp cells belong to the shell, including after resize.
    s.wait('P18_PTY rows=21 cols=61 verified=1 slot=0')
    s.wait('P14_COMMIT app=9 x=1290 y=184 w=1266 h=1080')
    time.sleep(.5)
    type_text('pt')
    s.wait('PTY_PROBE rows=21 cols=61', s.key('ret'))
    time.sleep(.5)
    # Paste onto the real PTY, then select the echoed cells, not a JS
    # input mirror. Recopy "abc中a" for the Notes and disk checks below.
    tap(1160, 116)
    time.sleep(.4)
    s.key('a')
    time.sleep(.4)
    s.key('ctrl', 'shift', 'a')
    s.shot('terminal')
    tap(1114, 116)
    s.wait('P18_PTY rows=21 cols=55 verified=1 slot=0', s.key('alt', 'equal'))
    s.wait('P14_COMMIT app=9 x=1416 y=184 w=1140 h=1080')
    s.wait('P18_PTY rows=21 cols=55 verified=1 slot=1', s.key('ctrl', 'shift', 't'))
    time.sleep(.5)
    type_text('pt')
    s.wait('PTY_PROBE rows=21 cols=55', s.key('ret'))
    s.shot('resized')
    # A PTY disconnect is not an Enter. Verify the shell doesn't run a
    # half-typed command when the user closes an individual tab.
    type_text('pt')
    time.sleep(.35)
    closed = s.key('ctrl', 'shift', 'w')
    s.wait('DAILY_SHELL_REAPED', closed)
    s.wait('P26_PTY closed slot=1', closed)
    if s.log().count('PTY_PROBE ') != 2:
        raise RuntimeError('Closing tab ran unsubmitted command')
    s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
    type_text('notes')
    s.wait('P11_READY key=notes ', s.key('ret'))
    s.wait('P14_COMMIT app=1 x=4 y=184 w=2552')
    tap(122)
    tap(200, 256)
    s.key('b')
    s.shot('notes')
    tap(44)
    s.wait('P14_SPACE space=1 move=0', s.key('alt', '1'))
    tap(810, 375)
    closed = s.key('alt', 'f4')
    s.wait('SHELL_WINDOW 8 0 ', closed)
    s.wait('DAILY_SHELL_REAPED', closed)
    s.wait('P14_COMMIT app=12 x=4 y=184 w=2552', closed)
    tap(475)  # Tabs
    s.shot('tabs')
    s.wait('P18_TAB active=1', tap(45))
    tap(390)
    s.shot('returned')
    tap(177)
    s.shot('save')
    tap(420, 160)
    type_text('roundtrip')
    s.wait('DAILY_SAVED verified=1', s.key('ret'))
    s.shot('saved')
    expected = crop(20, 191, 66, 20)
    tap(40)
    s.shot('files')
    tap(590)
    tap(200, 160)
    type_text('trip')
    s.key('ret')
    s.shot('search')
    tap(640, 206)
    s.shot('opened')
    if crop(20, 191, 66, 20) != expected:
        raise RuntimeError('Search result did not open saved content')
    tap(45)
    tap(668)
    s.shot('recent')
    tap(640, 206)
    if crop(20, 191, 66, 20) != expected:
        raise RuntimeError('Recent did not open saved content')
    tap(45)
    tap(512)
    s.wait('P18_TAB active=0', tap(640, 178))
    s.shot('draft')
    tap(176)
    tap(420, 160)
    type_text('draft')
    s.wait('DAILY_SAVED verified=1', s.key('ret'))
    s.shot('restored')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=25)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root.resolve(), work/'root')
        build(args.sdk, work)
        boot(args, work, exercise)
        for file, expected in [('draft', 'abc中'), ('roundtrip', 'abc中ab')]:
            result = subprocess.check_output(['debugfs', '-R', 'cat /home/misa/'+file,
                                              work/'wayland.img'])
            if result != expected.encode():
                raise RuntimeError(f'Unexpected {file} ({len(result)} bytes)')
    print('PASS PTY command/resize, tabs, search/recent and editor → terminal → notes → editor UTF-8')
