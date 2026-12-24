"""Migration rollback, native safe mode and bounded restore on a private disk."""
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments

HOME = '/home/misa/'
OLD = '.ewwayd-shell-v1'
NEW = '.ewwayd-shell-v2'
SAVED = '.ewwayd-resume-v1'


def scenario(proc, work, _, timeout):
    if work.name == 'safe':
        # Safe mode deliberately has no P17 keymap and no resident process.
        if 'QMP' not in json.loads(proc.stdout.readline()):
            raise RuntimeError('Missing QMP')
        qmp(proc, 'qmp_capabilities')
        s = Seat.__new__(Seat)
        s.work, s.proc, s.timeout = work, proc, timeout
        s.wait('P20_SAFE consumed=1')
        s.wait('SHELL_READY 2560x1440')
        time.sleep(.4)
        s.wait('SHELL_WINDOW 0 1 ', s.key('f2'))
        s.shot('native')
        if any(k in s.log() for k in ('P15_START', 'P19_STATE', 'P20_RESTORE', 'P11_ENTRY', 'P17_INIT')):
            raise RuntimeError('Optional modules active in safe session')
        return
    s = Seat(proc, work, timeout)

    def menu():
        s.wait('P20_MENU open', s.key('ctrl', 'alt', 'y'))

    def command(op):
        s.wait(f'P20_SESSION op={op} ok=1', s.key(str(op)))

    if work.name == 'save':
        s.wait('P20_MIGRATE EW1 upgraded=1 fallback=0')
        s.wait('P11_READY key=editor ', s.key('alt', 'e'))
        s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
        s.wait('P11_READY key=terminal ', s.key('alt', 'ret'))
        menu()
        command(1)
        s.wait('P20_SAVE apps=2 space=2')
        s.shot('saved')
        command(3)
        s.shot('safe-next')
    elif work.name == 'restore':
        s.wait('P20_MIGRATE EW1 upgraded=0 fallback=1')
        s.wait('SHELL_PREFS_LOADED')
        s.wait('P20_RESTORED space=2')
        s.wait('P11_READY key=editor ')
        s.wait('P11_READY key=terminal ')
        s.wait('P14_TILE space=2 mode=3 app=9 ')
        s.shot('terminal')
        start = s.key('alt', '1')
        s.wait('P14_TILE space=1 mode=3 app=12 ', start)
        s.shot('editor')
        menu()
        command(2)
    else:
        s.wait('P20_MIGRATE EW1 upgraded=0 fallback=1')
        if 'P20_RESTORE' in s.log() or 'SHELL_WINDOW' in s.log():
            raise RuntimeError('Forgotten session was restored')


def run(args, tmp):
    base = args.output
    disk = tmp/'guest.img'
    subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                    '-d', args.root, disk, '512M'], check=True)
    owner = guest_home(args.root, disk, install=True)

    def read(name):
        return subprocess.check_output(['debugfs', '-R', 'cat '+HOME+name, disk])

    def put(name, data, replace=False):
        path = HOME+name
        commands = [f'rm {path}'] if replace else []
        (tmp/'fixture').write_bytes(data)
        commands.append(f'write fixture {path}')
        for field in ('uid', 'gid'):
            commands.append(f'set_inode_field {path} {field} {owner[field]}')
        subprocess.run(['debugfs', '-w', '-f', '-', disk], input='\n'.join(commands)+'\n',
                       cwd=tmp, text=True, check=True)
        if read(name) != data:
            raise RuntimeError('Guest fixture mismatch')

    def boot(case):
        args.output = base/case
        work = tmp/case
        work.mkdir()
        boot_image(args, work, scenario, disk, snapshot=False)

    original = b'EW1:11110001\n'
    put(OLD, original)
    boot('save')
    if read(OLD) != original or read(NEW) != b'EW2:11110000000000001\n':
        raise RuntimeError('Migration changed source or lost pin/theme bits')
    saved = read(SAVED)
    if len(saved) != 18 or saved[:6] != b'ERS1\1\2' or set(zip(saved[6:10:2], saved[7:10:2])) != {(12, 0), (9, 1)} or any(saved[10:]):
        raise RuntimeError('Unexpected resume record')
    print('PASS EW1 migration and launch-set bytes')
    boot('safe')
    if read(SAVED) != saved:
        raise RuntimeError('Safe mode changed saved session')
    print('PASS one-shot native safe mode, no extensions, native Notes launched')
    put(NEW, b'EW2:0', True)
    boot('restore')
    if read(NEW) != b'EW2:0' or read(OLD) != original:
        raise RuntimeError('Migration rollback modified evidence')
    boot('forgotten')
    print('PASS damaged EW2 fallback, editor and terminal on correct workspaces, forget')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        run(arguments(), Path(tmp))
