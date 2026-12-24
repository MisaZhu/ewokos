"""Touch-only P19 plugin management on a private guest."""
import json
from pathlib import Path
import re
import shutil
import struct
import tempfile
import time
import argparse

from test_desktop import qmp
from test_wayland_native import PORT, boot


def replay(root):
    data = bytearray()

    def finger(ms, phase, x, y):
        # P7 touch frame with one active slot, 1280x720 dp at 200%.
        data.extend(struct.pack('<6H', 0x8000, 1, ms, 0x8000 | phase << 8, x*2, y*2))

    def tap(x, y, pause=400):
        finger(pause, 1, x, y)
        finger(90, 3, x, y)

    tap(32, 30, 2600)       # Help
    tap(686, 75)            # Plugins
    tap(452, 376, 850)      # Install
    tap(640, 376, 900)      # Update
    tap(452, 436, 900)      # Disable
    tap(826, 376, 900)      # Enable
    tap(826, 496, 900)      # Undo theme
    tap(452, 496, 900)      # Export
    tap(640, 436, 900)      # Remove
    tap(826, 436, 900)      # Import
    tap(640, 436, 900)      # Remove
    tap(884, 204, 900)      # Close
    (root/'etc/wayland-touch.bin').write_bytes(data)
    (root/'etc/wayland-touch-boot').touch()


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Expected a QMP greeting')
    qmp(proc, 'qmp_capabilities')
    deadline = time.monotonic()+timeout
    shots = {'P19_COMMAND op=2 ok=1': 'updated', 'P19_COMMAND op=6 ok=1': 'imported'}
    while time.monotonic() < deadline:
        text = (work/'serial.log').read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P15_(FAIL|RESTART|INVALID|NATIVE)|SHELL_EXEC_FAIL|'
                r'EWWAYD_REJECT|NSH_WL_DISCONNECT|P19_REJECT|Error:', text):
            raise RuntimeError('Unexpected guest failure during replay')
        if 'WL_TOUCH_REPLAY_END' in text:
            break
        for pattern, name in list(shots.items()):
            if pattern in text:
                time.sleep(.25)
                qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')
                del shots[pattern]
        time.sleep(.06)
    else:
        raise TimeoutError('P19 touch replay')
    expected = [1, 2, 4, 3, 9, 7, 5, 6, 5]
    actual = re.findall(r'P19_COMMAND op=(\d+) ok=(\d+)', text)
    if actual != [(str(i), '1') for i in expected] or text.count('P19_MENU open') != 1:
        raise RuntimeError(f'Unexpected touch sequence: {actual}')
    if 'version=0 enabled=0 fault=0 subscriptions=0 rights=0' not in text.split('P19_STATE ')[-1]:
        raise RuntimeError('Uninstall failed to release subscription')
    print('PASS touch-only P19 management, hot update, disable, enable, theme, export, remove, import')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--inject', type=Path, required=True)
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--timeout', type=int, default=60)
    p.add_argument('--hvf', action='store_true')
    args = p.parse_args()
    if b'wayland-touch-boot' not in args.inject.read_bytes() or not (args.root/'etc/wayland-p17').exists():
        p.error('Requires P17=yes and a separate EW_P7_INJECT=yes build')
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        shutil.copy2(args.inject, args.root/'apps/ewwayd/ewwayd')
        replay(args.root)
        boot(args, work, scenario)
