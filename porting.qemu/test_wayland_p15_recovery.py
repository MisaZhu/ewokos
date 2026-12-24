"""Exercise P15 action routing, subscriptions and panel recovery on a disposable disk."""
import argparse
import json
from pathlib import Path
import re
import secrets
import sys
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import PORT, boot

sys.path.insert(0, str(PORT.parent / 'system/xwin/apps/ewwayd/tests'))
from test_p8_lock import set_password


def build(sdk, work, stall):
    source = PORT.parent / 'system/xwin/apps/ewwayd/tests/p15-guest.c'
    obj = work / 'guest.o'
    subprocess.run(['aarch64-none-elf-gcc', '-march=armv8-a', '-mno-outline-atomics',
                    '-O2', '-std=c99', '-D__ewokos__=1', '-Wall', '-Wextra', '-Werror',
                    '-I', sdk / 'include', '-c', source, '-o', obj], check=True)
    subprocess.run(['aarch64-none-elf-ld', '-Ttext=100', obj, '-o', work / ('root/apps/nsh/wlnsh' if stall else 'root/bin/wlsession'),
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
                    r'panic|P15_FAIL|P11_FALLBACK|SHELL_(EXEC|FORK)_FAIL|'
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

    if args.stall:
        wait('P15_NATIVE reason=timeout')
        time.sleep(.4)
        click(proc, (180, 42))
        wait('SHELL_MENU 1')
        text = serial.read_text(errors='replace')
        if text.count('P15_STALL epoch=') != 3 or text.count('reason=timeout') != 3 or 'P15_READY' in text:
            raise RuntimeError('Unexpected watchdog transitions')
        print('PASS three stalled first frames, bounded restart and native menu after timeout')
        return

    wait('P15_READY')
    wait('P15_IDLE_END')
    idle = serial.read_text(errors='replace').split('P15_IDLE_START')[1].split('P15_IDLE_END')[0]
    frames = idle.count('P15_FRAME')
    if frames > 1:  # A minute boundary may change the clock during this sample.
        raise RuntimeError('Excess idle frames: ' + idle)
    print(f'PASS idle frames={frames} during 3.8 s (at most one clock update)')
    wait('P15_COUNTER_READY')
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
    key('alt', 'shift', '2')
    wait('P15_RECOVERY_OK')
    time.sleep(.4)
    if sample() != after:
        raise RuntimeError('Counter changed after panel recovery')
    qmp(proc, 'screendump', filename=str(work/'recovered.png'), format='png')
    key('alt', 'shift', '1')
    wait('P15_REARMED')
    key('ctrl', 'alt', 'l')
    wait('WL_LOCKED')
    wait('P15_LOCK_ISOLATED')
    for chord in [('alt', 'f1'), ('alt', 'ret'), ('alt', 'spc'), ('alt', '2'), ('alt', 'f4'), ('f3',), ('esc',)]:
        key(*chord)
        time.sleep(.2)
    click(proc, (180, 40))
    if sample() == after:
        raise RuntimeError('Counter exposed while locked')
    for ch in password:
        key(ch)
        time.sleep(.2)
    key('ret')
    wait('WL_UNLOCKED')
    wait('P15_UNLOCK_OK')
    time.sleep(.4)
    if sample() != after:
        raise RuntimeError('Counter changed across lock and unlock')
    key('ctrl', 'alt', 's')
    wait('WL_STANDBY heads=')
    wait('P15_SUSPENDED')
    key('f3')
    wait('WL_RESUMED heads=')
    wait('P15_PASS')
    time.sleep(.5)
    if sample() != after:
        raise RuntimeError('Counter changed across display standby')
    click(proc, (x+560, y+615))
    if sample() == after:
        raise RuntimeError('Counter is unresponsive after wake')
    text = serial.read_text(errors='replace')
    locked = text.split('WL_LOCKED', 1)[1].split('WL_UNLOCKED', 1)[0]
    if password in text or re.search('SHELL_WINDOW 1 1 |WL_LOCK_DENIED', text) or re.search(
            'P15_(START|READY|ACTION|FRAME)|P17_ACTION|P14_SPACE|SHELL_MENU|SHELL_LAUNCH', locked):
        raise RuntimeError('Unexpected shortcut or shell activation on locked seat')
    print('PASS lock shortcut isolation, login, single shell after wake and counter state')
    for marker, count in [('SHELL_WINDOW 2 1 ', 1), ('P15_REJECT', 1),
                          ('P15_RESTART ', 2), ('P15_NATIVE ', 1)]:
        if text.count(marker) != count:
            raise RuntimeError(f'Expected {count} occurrences of {marker!r}')
    print('PASS authenticated loans, eight module switches, crash recovery, '
          'native fallback, counter pixels, manual rearm and lock isolation')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--stall', action='store_true', help='simulate a hung renderer on a private image')
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=150)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        if not (args.root/'etc/wayland-p15').is_file() or not (args.root/'bin/ewctl').is_file():
            raise RuntimeError('Build a P15 Wayland rootfs first')
        # Match the existing P8/P9 login fixture. Only the disposable copy
        # gets this one-use account password. The guest still uses sessiond.
        password = ''.join(secrets.choice('qwertyuiop') for _ in range(7))
        if not args.stall:
            set_password(args.root, password)
        build(args.sdk, work, args.stall)
        boot(args, work, scenario)
