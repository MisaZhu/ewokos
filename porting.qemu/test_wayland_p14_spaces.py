"""Check workspace controls and ewctl on two boots of one private P14 guest."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

import test_desktop
from test_desktop import click, qmp
from test_wayland_native import PORT, boot, boot_image


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    deadline = time.monotonic() + timeout

    def wait(marker, after=None):
        while time.monotonic() < deadline:
            log = serial.read_text(errors='replace')
            if proc.poll() is not None or any(m in log for m in ['panic', 'P14_FAIL', 'SHELL_EXEC_FAIL']):
                raise RuntimeError('Guest failure')
            if marker in (log.partition(after)[2] if after else log):
                return
            time.sleep(.05)
        raise TimeoutError(marker)

    if work.name == 'restart':
        wait('P14_RESTART_OK')
        print('PASS workspace count, layouts, names and assignments persisted across restart')
        return
    wait('P14_UI_READY')
    compact = test_desktop.W == 1280
    menu = (396, 40) if compact else (1228, 40)
    click(proc, menu)
    qmp(proc, 'screendump', filename=str(work/'spaces.png'), format='png')
    click(proc, (554, 460) if compact else (882, 460))
    wait('P14_MODE space=1 mode=1')
    wait("P14_PREFS_SAVED", after="P14_MODE space=1 mode=1")
    if compact:
        click(proc, menu)
        click(proc, (354, 160))
    else:
        click(proc, (620, 40))
    time.sleep(.4)
    qmp(proc, 'screendump', filename=str(work/'overview.png'), format='png')
    click(proc, (206, 816) if compact else (398, 1356))
    wait("P14_SPACE space=2 move=0", after="P14_MODE space=1 mode=1")
    print('PASS selecting an empty workspace from Overview previews')
    time.sleep(.8)
    print('PASS ewctl launch assignment, nonempty workspace guard, move and layout menu via pointer')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    parser.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--compact', action='store_true', help='run at 640 x 450 logical pixels')
    parser.add_argument('--timeout', type=int, default=60)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        first, restart = Path(tmp)/'first', Path(tmp)/'restart'
        first.mkdir()
        restart.mkdir()
        args.root = shutil.copytree(args.root, first/'root')
        if args.compact:
            test_desktop.W, test_desktop.H = 1280, 900
            display = args.root/'etc/display.json'
            display.write_text(json.dumps({**json.loads(display.read_text()), 'width': 1280, 'height': 900}))
        src = PORT.parent/'system/xwin/apps/ewwayd/tests/p14-spaces.c'
        obj = first/'probe.o'
        subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                        '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                        '-I', args.sdk/'include', '-c', src, '-o', obj], check=True)
        subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', args.root/'bin/wlsession',
                        '-L', args.sdk/'lib', '-lsocket', '--start-group', '-lewoksys', '-lc',
                        '-lgloss', '-lopenlibm', '--end-group'], check=True)
        output = args.output
        args.output = output/'first'
        boot(args, first, exercise)
        args.output = output/'restart'
        boot_image(args, restart, exercise, first/'wayland.img', snapshot=False)
