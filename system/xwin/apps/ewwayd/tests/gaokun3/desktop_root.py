"""Build a private 512 MiB GK3 Desktop 2 root from an offline image, never a device."""
import argparse
import hashlib
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tempfile

BASE = {
    '/etc/init.rd': '7b6ac857efff6bcc945853c50640c3acce4f7c7411f6292f61d58e063a0d6f00',
    '/bin/shell': '3b6e497699f29e7d9b822d555f3108a2862be181a97c3bf8a5e7442e1ac46f5d',
}
BOOT = {'/bin/wl_session10': 0o755, '/sbin/wl_boot': 0o755, '/etc/wl_boot.rd': 0o644,
        '/etc/init0.rd': 0o644, '/etc/wl_keep': 0o644}
SELECTORS = {'/etc/wayland-p'+p for p in ('11', '12', '15', '17')}
REQUIRED = {'/apps/ewwayd/ewwayd', '/apps/nsh/wlnsh'}
SIZE = 512 * 1024 * 1024


def require(test, reason):
    if not test:
        raise ValueError(reason)


def sha(path):
    h = hashlib.sha256()
    with path.open('rb') as src:
        for part in iter(lambda: src.read(1024*1024), b''):
            h.update(part)
    return h.hexdigest()


def gather(stage):
    require(not stage.is_symlink() and stage.is_dir(), 'invalid stage')
    entries = {}
    for file in sorted(stage.rglob('*')):
        mode = file.lstat().st_mode
        if stat.S_ISDIR(mode):
            continue
        require(stat.S_ISREG(mode), 'unsafe stage file: '+str(file))
        name = '/'+file.relative_to(stage).as_posix()
        require(re.fullmatch(r'/[a-zA-Z0-9_@./+-]+', name), 'unsupported debugfs path: '+name)
        require(stat.S_IMODE(mode) in (0o644, 0o755), 'unexpected permissions: '+name)
        entries[name] = (file, stat.S_IMODE(mode), sha(file))
    return entries


def debug(image, commands, *, write=False, inspect=False):
    # debugfs can return zero after a failed command. Require a clean command
    # stream and independently read back every byte and inode after fsck.
    args = ['debugfs'] + (['-w'] if write else []) + ['-f', '-', image.name]
    p = subprocess.run(args, input='\n'.join(commands)+'\n', text=True, check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.STDOUT, cwd=image.parent,
                       env=dict(os.environ, LC_ALL='C'))
    lines = p.stdout.split('debugfs: ')
    require(lines[0].startswith('debugfs ') and len(lines) == len(commands)+1,
            'invalid debugfs response')
    results = {}
    for command, line in zip(commands, lines[1:]):
        echoed, _, reply = line.partition('\n')
        require(command == echoed, 'debugfs command mismatch')
        if not inspect:
            require(not reply.strip() or
                    (command.startswith('write ') and re.fullmatch(r'Allocated inode: \d+', reply.strip())),
                    'failed: '+command+' '+reply[:160])
        results[command] = reply
    return results


def inspect(image, paths):
    result = {}
    for command, info in debug(image, ['stat '+p for p in sorted(paths)], inspect=True).items():
        path = command[5:]
        if 'File not found by ext2_lookup' in info:
            continue
        m = re.search(r'Type:\s+(\w+)\s+Mode:\s+([0-7]+).*?User:\s+(\d+)\s+Group:\s+(\d+)'
                      r'.*?Links:\s+(\d+)', info, re.S)
        require(m, 'unrecognized inode: '+path)
        result[path] = (m[1], int(m[2], 8), int(m[3]), int(m[4]), int(m[5]))
    return result


def verify(image, entries):
    paths = {**BASE, **{name: value[2] for name, value in entries.items()}}
    debug(image, ['dump '+name+' check'+str(i) for i, name in enumerate(paths)])
    for i, (name, digest) in enumerate(paths.items()):
        require(sha(image.parent/('check'+str(i))) == digest, 'readback failed: '+name)


def install(image, entries):
    dirs = {str(d) for name in entries for d in PurePosixPath(name).parents if str(d) != '/'}
    baseline = {'/bin/shell': ('regular', 0o755, 0, 0, 1), '/etc/init.rd': ('regular', 0o644, 0, 0, 1)}
    names = dirs | entries.keys() | baseline.keys() | {'/etc/cap.json', '/home/misa'}
    before = inspect(image, names)
    require(not (set(BOOT) | {'/etc/cap.json'}) & before.keys(), 'existing boot override or cap policy')
    require(all(before.get(k) == v for k, v in baseline.items()), 'unexpected BSP permissions')
    require(before.get('/home/misa', ())[:4] == ('directory', 0o750, 100, 100), 'wrong home')
    verify(image, {})
    cmds = []

    def perms(name, mode):
        for field, value in [('mode', '0%o' % mode), ('uid', '0'), ('gid', '0')]:
            cmds.append('set_inode_field '+name+' '+field+' '+value)

    for name in sorted(dirs):
        if name in before:
            kind, mode, uid, gid, _ = before[name]
            require(kind == 'directory' and uid == gid == 0 and mode == 0o755,
                    'unexpected parent: '+name)
        else:
            cmds.append('mkdir '+name)
            perms(name, 0o40755)

    for i, name in enumerate(sorted(entries, key=lambda n: (n == '/etc/init0.rd', n))):
        src, mode, _ = entries[name]
        if name in before:
            kind, _, uid, gid, links = before[name]
            require(kind == 'regular' and uid == gid == 0 and links == 1,
                    'unexpected destination: '+name)
            cmds.append('rm '+name)
        local = 'payload'+str(i)
        shutil.copyfile(src, image.parent/local)
        cmds.append('write '+local+' '+name)
        perms(name, stat.S_IFREG | mode)
    debug(image, cmds, write=True)
    subprocess.run(['e2fsck', '-fn', image], check=True)
    after = inspect(image, names)
    for name in dirs:
        require(after[name][:4] == ('directory', 0o755, 0, 0), 'directory changed: '+name)
    for name in [*baseline, '/home/misa']:
        require(after[name] == before[name], 'preserved inode changed: '+name)
    for name, (_, mode, _) in entries.items():
        require(after[name] == ('regular', mode, 0, 0, 1), 'installed inode mismatch: '+name)
    verify(image, entries)
    with image.open('rb') as f:
        f.seek(1024+12)
        free = int.from_bytes(f.read(4), 'little') * 4096
    require(free >= 16*1024*1024, 'insufficient headroom')
    print('PASS', len(entries), 'files, SHA-256 and owners/modes;', free, 'bytes free')


def make(original, apps, boot, output):
    require(original.is_file() and not original.is_symlink() and original.stat().st_size == SIZE,
            'expected offline 512 MiB ext3 root file')
    require(not output.exists() and not output.is_symlink(), 'output exists')
    entries = gather(apps)
    for name in entries:
        require(name.startswith(('/apps/', '/usr/')) or name in SELECTORS | {'/bin/ewctl', '/bin/wlsession'},
                'unexpected app file: '+name)
    require(all(entries[k][1] == 0o755 for k in REQUIRED), 'missing programs')
    require(all(entries[k][0].read_bytes() == b'1\n' and entries[k][1] == 0o644
                for k in SELECTORS), 'bad Wayland selector')
    guard = gather(boot)
    require({k: v[1] for k, v in guard.items()} == BOOT, 'unexpected boot files')
    entries.update(guard)
    with tempfile.TemporaryDirectory(dir=output.parent) as tmp:
        image = Path(tmp)/'root.img'
        with image.open('xb') as dst, original.open('rb') as src:
            os.fchmod(dst.fileno(), 0o600)
            shutil.copyfileobj(src, dst)
        with image.open('rb') as f:
            f.seek(1024)
            sb = f.read(128)
        require(sb[56:58] == b'\x53\xef' and int.from_bytes(sb[4:8], 'little') == SIZE//4096
                and int.from_bytes(sb[24:28], 'little') == 2 and sb[88:90] == b'\x80\0'
                and sb[92] & 4, 'wrong ext3 geometry')
        # Journal replay only on the copy. Never force potentially destructive fsck repairs.
        p = subprocess.run(['e2fsck', '-pf', image])
        require(p.returncode in (0, 1), 'source requires manual repair')
        install(image, entries)
        require(image.stat().st_size == SIZE, 'image size changed')
        os.link(image, output)
        print(sha(output), output)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('original', 'apps', 'boot', 'output'):
        parser.add_argument(key, type=Path)
    make(**vars(parser.parse_args()))
