"""P19 permissions, hot import/export, quarantine and recovery on one private guest disk."""
import json
from pathlib import Path
import subprocess
import tempfile

from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments

HOME = '/home/misa/'
PRIMARY = '.ewwayd-plugin-v1'
EXCHANGE = 'Plugins.json'


def scenario(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def action(op, ok=1):
        start = s.key(str(op))
        s.wait(f'P19_COMMAND op={op} ok={ok}', start)
        return start

    def state(v, enabled, rights, start=0, fault=0):
        s.wait(f'P19_STATE version={v} enabled={enabled} fault={fault} '
               f'subscriptions={int(bool(rights))} rights={rights}', start)

    s.wait('P19_MENU open', s.key('ctrl', 'alt', 'p'))
    if work.name == 'denied':
        state(0, 0, 0)
        state(1, 1, 13, action(1))
        state(2, 1, 13, action(2))
        start = action(6, 0)
        s.wait('P19_REJECT Invalid package or permissions', start)
        if 'P19_STATE' in s.log()[start:]:
            raise RuntimeError('Invalid import changed active module')
        s.shot('denied')
        state(2, 1, 13, action(8))
        action(7)
    elif work.name == 'recovery':
        state(2, 1, 13)  # primary was deliberately corrupted
        s.shot('recovered')
        state(2, 1, 13, action(8))
        state(0, 0, 0, action(5))
        start = action(6)
        state(3, 1, 2, start)
        state(3, 1, 0, start, fault=1)
        s.wait('P19_ASSETS app=0 theme=0', start)
        s.shot('quarantined')
        action(9, 0)
        state(3, 0, 0, action(4))
    elif work.name == 'disabled':
        state(3, 0, 0)
        state(0, 0, 0, action(5))
        action(3, 0)
        action(9, 0)
        s.shot('removed')
    else:
        state(0, 0, 0)
        action(8, 0)
        if 'subscriptions=1' in s.log():
            raise RuntimeError('Uninstalled module revived after reboot')


def run(args, tmp):
    base = args.output
    disk = tmp/'guest.img'
    subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                    '-d', args.root, disk, '512M'], check=True)
    owner = guest_home(args.root, disk, install=True)

    def fixture(name, data, replace=False):
        path = HOME+name
        commands = [f'rm {path}'] if replace else []
        (tmp/'fixture').write_bytes(data)
        commands.append(f'write fixture {path}')
        for field in ['uid', 'gid']:
            commands.append(f'set_inode_field {path} {field} {owner[field]}')
        subprocess.run(['debugfs', '-w', '-f', '-', disk], input='\n'.join(commands)+'\n',
                       cwd=tmp, text=True, check=True)
        if read(name) != data:
            raise RuntimeError('Guest fixture mismatch')

    def read(name):
        return subprocess.check_output(['debugfs', '-R', 'cat '+HOME+name, disk])

    def boot(case):
        args.output = base/case
        work = tmp/case
        work.mkdir()
        boot_image(args, work, scenario, disk, snapshot=False)

    # Valid clock capability, but an undeclared application registration.
    package = dict(api=1, id='desk.clock', version=3, enabled=1,
                   source='clock', permissions=1, label='Desk', app='notes', alias='Extra')
    fixture(EXCHANGE, json.dumps(package).encode())
    boot('denied')
    exported = read(EXCHANGE)
    if exported != read(PRIMARY) or exported != read(PRIMARY+'.bak'):
        raise RuntimeError('Export differs from committed state')
    snapshot = json.loads(exported)
    if snapshot['version'] != 2 or snapshot['permissions'] != 13 or snapshot['label'] != 'Time':
        raise RuntimeError('Failed update or rejected import mutated state')
    print('PASS denied undeclared app, preserved update and verified export')

    # QEMU virt has a working clock but no battery service.
    battery = dict(api=1, id='demo.power', version=3, enabled=1,
                   source='battery', permissions=2, label='Power')
    fixture(PRIMARY, b'{', True)
    fixture(EXCHANGE, json.dumps(battery).encode(), True)
    boot('recovery')
    if json.loads(read(PRIMARY))['enabled'] != 0:
        raise RuntimeError('Disabled state did not survive disk readback')
    print('PASS torn primary recovery, hot import, fault isolation, denied theme and disable')
    boot('disabled')
    if read(PRIMARY) != b'null\n' or read(PRIMARY+'.bak') != b'null\n':
        raise RuntimeError('Stale persisted module')
    fixture(PRIMARY, b'{', True)
    boot('removed')
    print('PASS reboot disabled, uninstall, no backup revival or subscription')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as tmp:
        run(arguments(), Path(tmp))
