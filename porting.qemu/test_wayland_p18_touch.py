"""Touch-only P18 tools, history and annotated region save on a private guest."""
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

    def drag(x, y, end_x, end_y):
        finger(750, 1, x, y)
        finger(120, 2, (x+end_x)//2, (y+end_y)//2)
        finger(120, 2, end_x, end_y)
        finger(100, 3, end_x, end_y)

    def tools(pause=600):
        tap(32, 30, pause)  # top bar help
        tap(785, 75)        # Tools header

    tools(2200)
    tap(455, 455)           # calculator
    tap(572, 394)           # 2
    tap(846, 454)           # +
    tap(710, 394)           # 3
    tap(572, 514)           # =
    tap(750, 514)           # Copy
    tools()
    tap(820, 392)           # clipboard
    tap(455, 514, 750)      # pause
    tap(455, 514)           # resume
    tap(555, 274)           # first entry
    tools()
    tap(640, 332)           # region
    drag(210, 120, 640, 440)
    drag(310, 215, 440, 360)
    tap(875, 26, 950)       # save
    tap(936, 26, 1200)      # exit
    tools()
    tap(820, 392)
    tap(640, 514)           # clear
    tap(880, 186)
    (root/'etc/wayland-touch.bin').write_bytes(data)
    (root/'etc/wayland-touch-boot').touch()


def scenario(proc, work, _, timeout):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Expected a QMP greeting')
    qmp(proc, 'qmp_capabilities')
    deadline = time.monotonic()+timeout
    shots = {'P18_CALC open': 'calc', 'P18_HISTORY count=1 paused=1': 'paused',
             'P18_EDIT mode=2': 'mark', 'P18_PNG': 'saved'}
    while time.monotonic() < deadline:
        text = (work/'serial.log').read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P15_(FAIL|RESTART|INVALID|NATIVE)|SHELL_EXEC_FAIL|'
                r'EWWAYD_REJECT|NSH_WL_DISCONNECT|P18_SAVE_FAILED|Error:', text):
            raise RuntimeError('Unexpected guest failure during replay')
        if 'WL_TOUCH_REPLAY_END' in text:
            break
        for pattern, name in list(shots.items()):
            if pattern in text:
                time.sleep(1.25 if name == 'mark' else .15)
                qmp(proc, 'screendump', filename=str(work/(name+'.png')), format='png')
                del shots[pattern]
        time.sleep(.06)
    else:
        raise TimeoutError('P18 touch replay')
    expected = ['P18_TOOLS open', 'P18_CALC open', 'P18_CALC copied', 'P18_TOOLS open',
                'P18_HISTORY count=1 paused=0', 'P18_HISTORY count=1 paused=1',
                'P18_HISTORY count=1 paused=0', 'P18_HISTORY selected', 'P18_TOOLS open',
                'P18_SELECT mode=2', 'P18_EDIT mode=2 x=420 y=240 w=861 h=641',
                r'P18_PNG name=\S+ bytes=[1-9]\d+ marks=1', 'P18_TOOLS open',
                'P18_HISTORY count=1 paused=0', 'P18_HISTORY count=0 paused=0']
    lines = re.findall(r'P18_(?:TOOLS|CALC|HISTORY|SELECT|EDIT|PNG)[^\r\n]*', text)
    if len(lines) != len(expected) or any(not re.fullmatch(p, line) for p, line in zip(expected, lines)):
        raise RuntimeError(f'Unexpected touch sequence: {lines}')
    print('PASS touch-only tools, calculator, pause/resume/select/clear, exact region, annotation and save')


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
