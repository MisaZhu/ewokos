"""P17 keyboard-only workflow on disposable AArch64 disks."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_desktop import qmp
from test_wayland_native import PORT, boot_image, guest_home
from test_wayland_p14 import TILE


class Seat:
    def __init__(self, proc, work, timeout, *, width=2560, height=1440, scale=200):
        self.proc, self.work, self.timeout = proc, work, timeout
        if 'QMP' not in json.loads(proc.stdout.readline()):
            raise RuntimeError('Missing QMP greeting')
        qmp(proc, 'qmp_capabilities')
        self.wait('P17_INIT mode=0')
        self.wait('P15_READY modules=255 ')
        self.wait(f'SHELL_READY {width}x{height}')
        self.wait(f'WL_DPI scale={scale} ')
        time.sleep(.35)

    def log(self):
        data = (self.work/'serial.log').read_text(errors='replace')
        if self.proc.poll() is not None or re.search(
                'panic|P15_(FAIL|RESTART|INVALID|REJECT|NATIVE)|SHELL_(EXEC|FORK)_FAIL|'
                'EWWAYD_REJECT|NSH_WL_DISCONNECT|P11_FALLBACK|Error:', data):
            raise RuntimeError('Guest failure')
        return data

    def wait(self, pattern, start=0):
        deadline = time.monotonic()+self.timeout
        while time.monotonic() < deadline:
            m = re.search(pattern, self.log()[start:])
            if m:
                return m.groups()
            time.sleep(.05)
        raise TimeoutError(pattern)

    def key(self, *codes):
        start = len(self.log())
        qmp(self.proc, 'send-key', keys=[dict(type='qcode', data=c) for c in codes],
            **{'hold-time': 80})
        time.sleep(.22)
        return start

    def shot(self, name):
        time.sleep(.3)
        qmp(self.proc, 'screendump', filename=str(self.work/(name+'.png')), format='png')


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    if work.name == 'conflict':
        s.wait('P17_KEYS rejected a=[1-9]\\d* b=[1-9]')
        s.wait('P17_KEYS rejected', s.key('ctrl', 'alt', 'r'))
        s.shot('conflict')
        s.key('esc')
        s.wait('P11_READY key=terminal ', s.key('alt', 'ret'))
        print('PASS shortcut conflict rejected on boot and reload, default Enter retained')
        return
    s.wait('P17_KEYS accepted', s.key('ctrl', 'alt', 'r'))
    s.wait('P17_ACTION help', s.key('alt', 'f1'))
    s.shot('guide')
    s.key('pgdn')
    s.shot('modes')
    s.key('pgup')
    # Run the first help entry via keyboard, then repeat its customized chord.
    s.wait('P11_READY key=terminal ', s.key('ret'))
    s.wait('P17_ACTION terminal', s.key('alt', 'u'))
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    s.shot('split')

    def geometry():
        latest = {}
        for row in TILE.findall(s.log()):
            space, mode, app, x, y, w, h, hidden = map(int, row)
            if space == 1 and mode == 3:
                latest[app] = x, w, hidden
        if latest.keys() != {9, 12} or latest[9][2] or latest[12][2]:
            raise RuntimeError(f'Unexpected split {latest}')
        return latest
    initial = geometry()
    offset = s.key('alt', 'equal')
    s.wait('P14_RATIO space=1 ratio=550', offset)
    s.shot('adjusted')
    adjusted = geometry()
    if adjusted[9][1] <= initial[9][1]:
        raise RuntimeError('Divider did not move')
    s.wait('P14_SPACE space=2 move=0', s.key('alt', 'pgdn'))
    s.wait('P14_SPACE space=1 move=0', s.key('alt', 'pgup'))
    s.shot('restored')
    if geometry() != adjusted:
        raise RuntimeError('Workspace lost split geometry')
    s.wait('P11_READY key=terminal ', s.key('alt', 'shift', 'ret'))
    s.shot('second-terminal')
    if s.log().count('P11_START key=terminal\n') != 2 or s.log().count('SHELL_WINDOW 8 1 ') != 2:
        raise RuntimeError('Single-instance or explicit new window failed')
    s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
    offset = s.key('alt', '1')
    s.wait('P14_SPACE space=1 move=0', offset)
    tiles = [tuple(map(int, row)) for row in TILE.findall(s.log()[offset:]) if row[0] == '1']
    if len(tiles) != 3 or tiles[0][5] != adjusted[9][1] or tiles[-1][2] != 9:
        raise RuntimeError(f'Second terminal or ratio lost: {tiles}')
    # Closing the focused terminal must remove the exact bottom-right tile.
    x, y, w, h = tiles[-1][3:7]
    s.wait(f'SHELL_WINDOW 8 0 {x} {y} {w} {h}', s.key('alt', 'f4'))
    print('PASS keyboard help, user binding, activation, split, ratio, workspace, new terminal and close')


def arguments():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--hvf', action='store_true')
    p.add_argument('--timeout', type=int, default=25)
    return p.parse_args()


if __name__ == '__main__':
    args = arguments()
    base = args.output
    for case, binding in [('custom', 'Alt+U'), ('conflict', 'Alt+E')]:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)/case
            work.mkdir()
            args.output = base/case
            disk = work/'image'
            subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                            '-d', args.root, disk, '512M'], check=True)
            owner = guest_home(args.root, disk, install=True)
            (work/'keys').write_text(json.dumps({'terminal': binding}))
            parent = '/home/misa/.config'
            prefs = parent+'/ewdesktop'
            filename = prefs+'/keyboard.json'
            commands = [f'mkdir {parent}', f'mkdir {prefs}', f'write keys {filename}']
            for path in [parent, prefs, filename]:
                for field in ['uid', 'gid']:
                    commands.append(f'set_inode_field {path} {field} {owner[field]}')
            subprocess.run(['debugfs', '-w', '-f', '-', disk], input='\n'.join(commands)+'\n',
                           cwd=work, text=True, check=True)
            boot_image(args, work, exercise, disk)
