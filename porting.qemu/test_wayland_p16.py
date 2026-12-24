"""Live P16 theme changes across four tiled clients on a disposable disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import PORT, boot, boot_image
from test_wayland_p14 import TILE


def build(sdk, work):
    source = PORT.parent / 'system/xwin/apps/ewwayd/tests/p16-guest.c'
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

    def log():
        data = serial.read_text(errors='replace')
        if proc.poll() is not None or re.search(
                r'panic|P16_FAIL|P11_FALLBACK|NSH_WL_DISCONNECT|SHELL_(EXEC|FORK)_FAIL|'
                r'P15_(INVALID|NATIVE|RESTART)|(?:Syntax|Reference|Type)Error:', data):
            raise RuntimeError('Guest failure')
        return data

    def wait(pattern):
        deadline = time.monotonic()+timeout
        while time.monotonic() < deadline:
            match = re.search(pattern, log())
            if match:
                return match.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def key(*codes):
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 75})
        time.sleep(.16)

    if work.name == 'restart':
        wait('P16_RESTART_OK')
        print('PASS Endor and user accent survived restart')
        return
    wait('P16_INIT theme=(?:forest|default) config=-1')
    wait('P16_SHOT fallback')
    clients = {1: 'notes', 8: 'files', 9: 'terminal', 12: 'editor'}
    tiles = {}
    for row in TILE.findall(log()):
        space, mode, app, x, y, w, h, hidden = map(int, row)
        if space == 1:
            tiles[app] = (x, y, w, h, hidden)
    if tiles.keys() != clients.keys() or any(t[-1] for t in tiles.values()):
        raise RuntimeError(f'Expected four visible tiles, got {tiles}')
    if 'P11_START key=notes' in log():
        raise RuntimeError('Expected native Notes')
    for app in ('files', 'terminal', 'editor'):
        wait('P11_READY key='+app+' ')

    def frame():
        path = work / 'frame.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440 guest')
        return data

    def region(data, tile):
        x, y, w, h, _ = tile
        return b''.join(data[3*(row*W+x):3*(row*W+x+w)] for row in range(y, y+h))

    time.sleep(.6)
    x, y, w, h, _ = tiles[12]
    # At 200%, P28 starts the first row at y+124 after its 52dp tab
    # strip and text padding. Keep the gutter, active tab and focus border
    # outside the sample so they cannot stand in for typed text or a caret.
    line = (x+76, y+116, 180, 64, 0)
    click(proc, (x+w//2, y+140))
    time.sleep(.3)
    empty = region(frame(), line)
    for ch in 'ewok':
        key(ch)
    time.sleep(.4)
    draft = region(frame(), line)
    if sum(a != b for a, b in zip(empty, draft)) < 300:
        raise RuntimeError('Editor did not accept input')
    samples = {}
    for name in ('fallback', 'preview', 'cancel', 'contrast', 'invalid', 'endor', 'override', 'native'):
        values = wait('P16_SHOT '+name+r' id=(\d+) preview=(\d+) bg=(\w+) term=(\w+) '
                      r'editor=(\w+) accent=(\w+) focus=(\w+) selection=(\w+)')
        tid, preview = values[:2]
        bg, term, editor, accent, focus, selection = [bytes.fromhex(v[-6:]) for v in values[2:]]
        if name == 'override' and accent.hex() != '226644':
            raise RuntimeError('Override ignored')
        target = {1: bg, 8: bg, 9: term, 12: editor}
        deadline = time.monotonic()+12
        while True:
            time.sleep(.25)
            data = frame()
            counts = {clients[i]: region(data, tiles[i]).count(color*4) for i, color in target.items()}
            bar = data[:W*3*80]
            # Sample only the focused editor, not adjacent windows in the same scanlines.
            modern = 'P23_CHROME ' in log()
            edge = region(data, (x, y-(92 if modern else 4), w, 4, 0))
            focused = focus*10 in edge if modern or tid != '0' else True
            if min(counts.values()) > 100 and accent*10 in bar and focused:
                break
            if time.monotonic() > deadline:
                raise RuntimeError(f'{name} pixels {counts}, bar {accent.hex()}, focus {focus.hex()}')
        # The two acknowledgements (Alt+2 and the guest's switch back)
        # restore focus and clear selection. The draft must still be there.
        content = region(data, line)
        if content.count(focus) < 48:
            raise RuntimeError(f'{name}: editor cursor missing')
        if name == 'cancel' and content != region_from_draft:
            raise RuntimeError('Edited text changed across preview/cancel')
        if name == 'fallback':
            region_from_draft = content
        if name == 'contrast':
            qmp(proc, 'screendump', filename=str(work / 'cursor.png'), format='png')
        key('ctrl', 'a')
        while region(frame(), line).count(selection) < 500:
            if time.monotonic() > deadline:
                raise RuntimeError(f'{name}: selected text not highlighted')
            time.sleep(.1)
        qmp(proc, 'screendump', filename=str(work / (name+'.png')), format='png')
        samples[name] = values
        print(f'PASS {name} id={tid} preview={preview} {counts}', flush=True)
        key('alt', '2')
    wait('P16_DONE')
    if samples['cancel'] != samples['fallback'] or samples['invalid'] != samples['contrast']:
        raise RuntimeError('Cancel or rejected reload changed theme')
    for app in clients:
        for theme, preview in [(int(samples["fallback"][0]), 0), (2, 1), (3, 0), (1, 0)]:
            wait(f'P16_APP key={clients[app]} id={theme} preview={preview}')
        if log().count(f'SHELL_WINDOW {app-1} 1 ') != 1:
            raise RuntimeError('Unexpected window recreation')
    print('PASS live theme, focus, native Notes, NSH Files, terminal and editor without remapping')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--sdk', type=Path, default=PORT.parent/'system/build_aarch64/virt')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=60)
    args = p.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work/'root')
        # Deliberately exercise the native Notes fallback alongside P11 clients.
        (args.root/'apps/nsh/res/p11/notes.tsx').unlink()
        build(args.sdk, work)
        boot(args, work, scenario)
        second = work/'restart'
        second.mkdir()
        args.output /= 'restart'
        boot_image(args, second, scenario, work/'wayland.img')
