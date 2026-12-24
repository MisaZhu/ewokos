"""P20 software fallback, quota recovery and display standby soak on a private disk."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from test_desktop import qmp, W, H
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat


def build(sdk, work):
    source = PORT.parent/'system/xwin/apps/ewwayd/tests/p20-pressure.c'
    obj = work/'guest.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk/'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', work/'root/bin/pt',
                    '-L', sdk/'lib', '-lg2dclient', '-lsocket', '--start-group',
                    '-lewoksys', '-lc', '-lgloss', '-lopenlibm', '--end-group'], check=True)


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(r'P20_RENDER backend=cpu g2d_node=[01]')
    s.wait('P11_READY key=terminal ', s.key('alt', 'ret'))
    s.wait('P14_COMMIT app=9 x=4 y=184 w=2552')
    time.sleep(.6)
    s.wait('P18_PTY rows=21 cols=126 verified=1 slot=0')
    s.key('p')
    s.key('t')
    s.wait('P20_PROBE_(OK|FAIL)', s.key('ret'))
    log = s.log()
    rows = re.findall(r'WL_BLIT mode=cpu .*?sample=(\d+) .*?equal=1', log)
    if (rows != list(map(str, range(32))) or 'P20_PROBE_FAIL' in log or
            'EWWAYD_CONNECTION_LIMIT' not in log or 'fallback=cpu' not in log or 'mode=g2d' in log):
        raise RuntimeError('Unexpected blit or quota results')
    print('PASS software desktop, 32/32 CPU patterns, G2D unavailable, link exhaustion and same-process recovery', flush=True)
    time.sleep(.6)
    s.shot('probe')

    def screen():
        path = work/'pixels.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Unexpected guest display size')
        return data

    def content():
        pixels = screen()
        # Probe output begins below the 48 dp tab strip and 6 dp inset.
        # Include prompt, command, output and cursor in the pixel check.
        return pixels[3*W*292:3*W*740]

    before = content()
    if len(set(before)) < 10:
        raise RuntimeError('Terminal output missing')
    start = time.monotonic()
    resume = []
    for cycle in range(args.cycles):
        pos = s.key('ctrl', 'alt', 's')
        s.wait('WL_STANDBY heads=1', pos)
        if any(screen()):
            raise RuntimeError(f'Visible content during standby at cycle {cycle}')
        pos = s.key('f3')
        value, = s.wait(r'WL_RESUMED heads=1 ms=(\d+)', pos)
        resume.append(int(value))
        s.wait('P15_READY modules=255 ', pos)
        time.sleep(.2)
        if content() != before:
            raise RuntimeError(f'Terminal pixels changed at cycle {cycle}')
    print(f'PASS standby cycles={len(resume)} black frames and restored content, max_resume_ms={max(resume)}', flush=True)
    loops = 0
    while time.monotonic()-start < args.seconds:
        s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
        s.wait('P14_SPACE space=1 move=0', s.key('alt', '1'))
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        s.wait(r'P15_FRAME epoch=\d+ overlay=0 ', s.key('esc'))
        loops += 1
        time.sleep(3)
    if content() != before or s.log().count('P11_READY key=terminal ') != 1:
        raise RuntimeError('Lost terminal across load or idle periods')
    s.shot('restored')
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    s.wait('P18_PTY rows=21 cols=61 verified=1 slot=0')
    s.wait('P18_PTY rows=21 cols=68 verified=1 slot=0', s.key('alt', 'equal'))
    s.wait('P18_PTY rows=21 cols=61 verified=1 slot=0', s.key('alt', 'minus'))
    print(f'PASS soak elapsed_s={time.monotonic()-start:.1f} loops={loops} and post-soak launch/resize')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=25, help='seconds per expected event')
    p.add_argument('--seconds', type=int, default=120, help='minimum soak, including wake cycles')
    p.add_argument('--cycles', type=int, default=20)
    args = p.parse_args()
    if args.cycles < 1 or args.seconds < 0:
        p.error('Expected positive cycles and nonnegative soak duration')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root.resolve(), work/'root')
        build(args.sdk, work)
        boot(args, work, exercise)
