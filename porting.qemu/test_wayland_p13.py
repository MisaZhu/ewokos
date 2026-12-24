"""Exercise P13 action routing, subscriptions and panel recovery on a disposable disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import PORT, boot


def build(sdk, work):
    source = PORT.parent / 'system/xwin/apps/ewwayd/tests/p13-guest.c'
    obj = work / 'guest.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk / 'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', work / 'root/bin/wlsession',
                    '-L', sdk / 'lib', '-lsocket', '--start-group', '-lewoksys', '-lc',
                    '-lgloss', '-lopenlibm', '--end-group'], check=True)


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    deadline = time.monotonic() + timeout

    def wait(pattern):
        while time.monotonic() < deadline:
            text = serial.read_text(errors='replace')
            if proc.poll() is not None or re.search(
                    r'panic|P13_FAIL|P11_FALLBACK|SHELL_(EXEC|FORK)_FAIL|'
                    r'WL_LOCK_UNAVAILABLE|(?:Syntax|Reference|Type)Error:', text):
                raise RuntimeError('Guest failure')
            found = re.search(pattern, text)
            if found:
                return found.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def key(*codes):
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 100})

    wait('P13_IPC_OK')
    wait('P13_COUNTER_READY')
    x, y = map(int, wait(r'SHELL_WINDOW 2 1 (\d+) (\d+) 960 1080'))

    def sample():
        move(proc, 16, 110)
        frame = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(frame), format='ppm')
        data = frame.read_bytes().split(b'\n', 3)[3]
        if len(data) != 3*W*H:
            raise RuntimeError('Expected 2560x1440 default guest')
        return b''.join(data[3*(row*W+x+400):3*(row*W+x+560)]
                        for row in range(y+310, y+455))

    time.sleep(.6)
    before = sample()
    click(proc, (x+560, y+615))
    after = sample()
    if sum(a != b for a, b in zip(before, after)) < 200:
        raise RuntimeError('Counter did not respond to +1')
    click(proc, (W-144, 40))
    wait('P13_RECOVERY_OK')
    time.sleep(.4)
    if sample() != after:
        raise RuntimeError('Counter changed after panel recovery')
    qmp(proc, 'screendump', filename=str(work/'recovered.png'), format='png')
    key('alt', '2')
    wait('P13_TERMINALS_OK')
    key('ctrl', 'alt', 'l')
    wait('WL_LOCKED')
    wait('P13_PASS')
    text = serial.read_text(errors='replace')
    for marker, count in [('SHELL_WINDOW 2 1 ', 1), ('SHELL_WINDOW 8 1 ', 2),
                          ('P13_PANEL restored', 2), ('P13_PANEL native-fallback', 1)]:
        if text.count(marker) != count:
            raise RuntimeError(f'Expected {count} occurrences of {marker!r}')
    print('PASS P13 IPC, CLI, watch limit, single counter, panel recovery/fallback, '
          'two terminal windows and lock privacy')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=150)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        if not (args.root/'etc/wayland-p12').is_file() or not (args.root/'bin/ewctl').is_file():
            raise RuntimeError('Build a P12-enabled P13 Wayland rootfs first')
        build(args.sdk, work)
        boot(args, work, scenario)
