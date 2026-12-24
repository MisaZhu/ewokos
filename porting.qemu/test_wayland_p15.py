"""Exercise the P15 resident on a disposable 2560x1440/200% AArch64 desktop.
--inject requires a separate EW_P7_INJECT=yes compositor. The first keyboard
launch arms the native touch replay, never an injection API in production.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import struct
import tempfile
import time

from test_desktop import click, qmp
from test_wayland_native import PORT, boot


def replay(root):
    payload = bytearray()
    # Wait for Notes focus, open the palette and choose Calculator. Use
    # the Dock to focus Notes and its own top-right button to close it.
    modern = (root/'etc/wayland-p17').is_file()
    close = (2512, 140) if modern else (1678, 264)
    for delay, x, y in [(2200, 136, 44), (1250, 1080, 412),
                        (3800, 1280 if modern else 1210, 1340), (1250, *close)]:
        for phase, ms in [(1, delay), (3, 100)]:
            payload.extend(struct.pack('<6H', 0x8000, 1, ms, 0x8001 | phase << 8, x, y))
    (root/'etc/wayland-touch.bin').write_bytes(payload)


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Missing QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work/'serial.log'

    def log():
        data = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P15_(FAIL|RESTART|INVALID|REJECT|NATIVE)|SHELL_EXEC_FAIL|EWWAYD_REJECT|NSH_WL_DISCONNECT', data):
            raise RuntimeError('Unexpected failure or fallback')
        return data

    def wait(pattern, start=0):
        end = time.monotonic()+timeout
        while time.monotonic() < end:
            match = re.search(pattern, log()[start:])
            if match:
                return match
            time.sleep(.06)
        raise TimeoutError(pattern)

    def frame(module, start):
        wait(rf'P15_FRAME epoch=\d+ overlay={module} ', start)
        time.sleep(.23)

    def key(*codes):
        start = len(log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 75})
        time.sleep(.2)
        return start

    def tap(x, y):
        start = len(log())
        click(proc, (2*x, 2*y))
        return start

    def capture(name):
        qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')

    def osd(visible):
        # Sample the right side over the desktop to distinguish resident,
        # native fallback and a stale toast. The left half is the terminal.
        end = time.monotonic()+6
        path = work/'osd.ppm'
        while time.monotonic() < end:
            qmp(proc, 'screendump', filename=str(path), format='ppm')
            magic, dims, limit, rgb = path.read_bytes().split(b'\n', 3)
            if (magic, dims, limit, len(rgb)) != (b'P6', b'2560 1440', b'255', 2560*1440*3):
                raise RuntimeError('Unexpected guest framebuffer')
            pos = 3*(1180*2560+1710)
            background = '171e1a' if 'P16_INIT theme=forest ' in log() else '142238'
            if (rgb[pos:pos+3].hex() == background) == visible:
                capture('osd' if visible else 'osd-cleared')
                return
            time.sleep(.12)
        raise RuntimeError('OSD visibility did not change')

    def search(query, action, chinese=False):
        frame(8, key('alt', 'spc'))
        if chinese:
            key('ctrl', 'spc')
        for c in query:
            key(c)
        if chinese:
            wait('P15_PINYIN commit', key('spc'))
            key('ctrl', 'spc')
        capture('search-'+query)
        start = key('ret')
        wait('P15_ACTION source=8 '+action, start)
        return start

    wait('SHELL_READY 2560x1440')
    wait('WL_DPI scale=200 ')
    wait('P15_READY modules=255 ')
    time.sleep(.35)
    capture('desktop')
    if args.mixed:
        wait('P15_MIXED native-bar')
        frame(8, tap(1210, 22))
        capture('native-bar')
        wait('P11_READY key=calc ', tap(540, 206))
        wait('P15_MIXED native-menu')
        wait('SHELL_MENU 1', tap(68, 22))
        time.sleep(.25)
        capture('native-menu')
        # The guest also opens each launcher via ewctl launch desktop.
        start = tap(112, 116)
        wait('P11_READY key=notes ', start)
        wait('SHELL_MENU 1', start)
        time.sleep(.25)
        frame(8, tap(112, 170))
        capture('desktop-alias')
        for letter in 'notes':
            key(letter)
        wait('P15_MIXED pass', key('ret'))
        if 'P11_START key=desktop' in log() or log().count('SHELL_MENU 1') != 2:
            raise RuntimeError('Unexpected second launcher')
        print('PASS P15 mixed native/NSH bar and launcher, CLI alias and focus')
        return
    if args.inject:
        start = key('f2')
        wait('SHELL_WINDOW 0 1 602 308 1120 800', start)
        frame(8, start)
        capture('touch-launcher')
        wait('P15_ACTION source=8 op=1 arg=2', start)
        wait('P11_READY key=calc ', start)
        capture('touch-calculator')
        wait('P15_ACTION source=0 op=1 arg=1', start)
        wait('SHELL_WINDOW 0 0 ', start)
        wait('WL_TOUCH_REPLAY_END', start)
        capture('touch-closed')
        if log().count('P11_START key=notes\n') != 1 or log().count('P11_START key=calc\n') != 1:
            raise RuntimeError('Unexpected touch launch count')
        print('PASS P15 native touch replay, launcher, switch via Dock and close')
        return

    # The UI uses physical keyboard events and filters both labels and aliases.
    wait('P11_READY key=terminal ', search('term', 'op=1 arg=9'))
    half = 1272 if 'P23_CHROME ' in log() else 1280
    wait(f'P14_RENDER key=terminal w={half} h=1080', search('left', 'op=13 '))
    osd(True)
    osd(False)
    wait('P11_READY key=network ', search('wifi', 'op=1 arg=14'))
    wait('SHELL_SWITCH', key('alt', 'tab'))
    wait('SHELL_WINDOW 8 0 ', key('alt', 'f4'))
    wait('SHELL_WINDOW 13 0 ', key('alt', 'f4'))
    wait('P11_READY key=notes ', search('biji', 'op=1 arg=1', chinese=True))
    wait('P11_READY key=calc ', tap(710 if 'P17_INIT ' in log() else 675, 670))
    frame(16, tap(290, 22))
    capture('overview')
    wait('P15_ACTION source=16 op=15 ', tap(320, 360))
    wait('SHELL_WINDOW 0 0 ', key('alt', 'f4'))
    wait('P14_SPACE space=2 move=0', tap(158,22))
    wait('P14_SPACE space=1 move=0', tap(114,22))
    frame(32, tap(1090,22))
    capture('control')
    dark = int('P16_INIT theme=forest ' in log())
    wait(f'SHELL_DARK {1-dark}', tap(960,178))
    time.sleep(.35)
    wait(f'SHELL_DARK {dark}', tap(960,178))
    time.sleep(.35)
    frame(64, tap(980,400 if 'P17_INIT ' in log() else 348))
    capture('notifications')
    frame(0, key('esc'))
    wait('P11_READY key=settings ', search('font','op=34 '))
    time.sleep(.45)
    capture('fonts')
    wait('P15_FONTS active', search('font','op=34 '))
    wait('SHELL_WINDOW 9 0 ', key('alt','f4'))
    wait('SHELL_WINDOW 1 0 ', key('alt','f4'))
    if log().count('P11_START key=settings\n') != 1 or log().count('P15_READY ') != 1:
        raise RuntimeError('Duplicate resident or settings instance')
    capture('closed')
    print('PASS P15 launcher, term/wifi/left, OSD, keyboard switch, Pinyin search, Dock, Overview, workspace, theme, notices, fonts and close')


if __name__=='__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    mode = p.add_mutually_exclusive_group()
    mode.add_argument('--inject', type=Path)
    mode.add_argument('--mixed', action='store_true', help='exercise mixed bar and launcher ownership')
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--timeout', type=int, default=35)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        if not (args.root/'etc/wayland-p15').is_file():
            p.error('Build with NSH=yes P12=yes P15=yes')
        if args.inject:
            if b'WL_TOUCH_REPLAY_END' not in args.inject.read_bytes():
                p.error('--inject requires EW_P7_INJECT=yes')
            args.root = shutil.copytree(args.root, work/'private')
            shutil.copy2(args.inject, args.root/'apps/ewwayd/ewwayd')
            replay(args.root)
        if args.mixed:
            from test_wayland_p15_recovery import build
            args.root = shutil.copytree(args.root, work/'root')
            (args.root/'etc/wayland-p15-mixed').touch()
            build(args.sdk, work, False)
        boot(args, work, exercise)
