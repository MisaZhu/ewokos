"""Boot private scratch disks to verify P11 opt-in and per-app fallback."""
import argparse
import json
from pathlib import Path
import re
import shutil
import tempfile
import time

from system.wayland_publish import P11_ENTRIES
from test_desktop import H, W, click, qmp
from test_wayland_native import PORT, boot


def exercise(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('No QMP greeting')
    qmp(proc, 'qmp_capabilities')
    serial = work / 'serial.log'
    selected = (work / 'rootfs/etc/wayland-p11').is_file()

    def log():
        text = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
            r'panic|P11_START key=notes|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|'
            r'EWWAYD_(REJECT|CLIENT_FAIL)|NSH_WL_(FAIL|ERROR)', text):
            raise RuntimeError('Unexpected launcher or runtime failure')
        return text

    def wait(pattern):
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            match = re.search(pattern, log())
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    wait('SHELL_READY 2560x1440')
    expected = set(P11_ENTRIES) - {'notes'} if selected else set()
    entries = re.findall(r'P11_ENTRY \d+ org\.ewokos\.(\w+)', log())
    if sorted(entries) != sorted(expected):
        raise RuntimeError(f'Unexpected P11 selection {entries}')

    for idx, key in enumerate(('notes', 'calc')):
        click(proc, (W//2 + (35 if idx else -35), H-50))
        if selected and idx:
            wait('P11_READY key=calc ')
        else:
            wait('APP_READY ' + key)
        x, y, w = map(int, wait(fr'SHELL_WINDOW {idx} 1 (\d+) (\d+) (\d+) '))
        qmp(proc, 'screendump', filename=str(work / (key+'.png')), format='png')
        click(proc, (x+w-12, y-12))
        wait(f'SHELL_WINDOW {idx} 0 ')
    starts = re.findall(r'P11_START key=(\w+)', log())
    if starts != (['calc'] if selected else []) or log().count('APP_READY notes') != 1:
        raise RuntimeError('Unexpected app instance or renderer')
    print('PASS native Notes, ' + ('NSH Calculator with missing Notes' if selected else 'native Calculator without opt-in'))


def run(args, case, remove):
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        local = argparse.Namespace(**vars(args))
        local.output = args.output / case
        local.root = shutil.copytree(args.root, work / 'rootfs')
        (local.root / remove).unlink()
        boot(local, work, exercise)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--kernel', type=Path, default=PORT / 'kernel/kernel8.img')
    parser.add_argument('--root', type=Path, default=PORT / 'system/.wayland-aarch64/current/rootfs')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--timeout', type=int, default=90)
    args = parser.parse_args()
    if (args.root / 'etc/wayland-p11').read_bytes() != b'1\n':
        parser.error('Expected an opted-in P11 root')
    run(args, 'disabled', 'etc/wayland-p11')
    run(args, 'missing-notes', 'apps/nsh/res/p11/notes.tsx')
