"""Stage native Wayland rootfs, validate it, and atomically select a release."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import tempfile


def require(ok, reason):
    if not ok:
        raise RuntimeError(reason)


def digest(path):
    h = hashlib.sha256()
    with path.open('rb') as f:
        for chunk in iter(lambda: f.read(1024 * 1024), b''):
            h.update(chunk)
    return h.hexdigest()


def inventory(root):
    files = {}
    for p in root.rglob('*'):
        require(not p.is_symlink(), f'unexpected symlink {p}')
        if not p.is_dir():
            require(p.is_file(), f'unexpected node {p}')
            files[str(p.relative_to(root))] = digest(p)
    require(files, 'empty rootfs')
    return files


def modes(root):
    return {str(p.relative_to(root)): p.stat().st_mode & 0o7777
            for p in root.rglob('*') if p.relative_to(root) != Path('lost+found')}


def profile(root):
    init = (root / 'etc/init.rd').read_text()
    require('/bin/wlsession' in init and not any(x in init for x in ('xsession', 'xserverd')),
            'unexpected Wayland init')
    rules = json.loads((root / 'etc/cap.json').read_text())['rules']
    commands = [r['cmd'] for r in rules]
    require(commands.count('/bin/wlsession') == 1 and '/bin/x/xsession' not in commands
            and '/apps/ewwayd/ewwayd' not in commands, 'unexpected session permissions')


P11_ENTRIES = ('desktop notes calc palette files terminal settings images editor calendar '
               'network browser media').split()


def p11_policy(root, nsh, compare_source=False):
    selector = root / 'etc/wayland-p11'
    dpi = root / 'etc/wayland-p12'
    resident = root / 'etc/wayland-p15'
    interaction = root / 'etc/wayland-p17'
    if interaction.exists() or interaction.is_symlink():
        require(not interaction.is_symlink() and interaction.is_file() and interaction.read_bytes() == b'1\n',
                'invalid P17 selector')
        require(resident.exists(), 'P17 needs P15 selector')
    if resident.exists():
        require(resident.read_bytes() == b'1\n', 'invalid P15 selector')
        require(dpi.exists(), 'P15 needs P12 selector')
    if dpi.exists():
        require(dpi.read_bytes() == b'1\n', 'invalid P12 selector')
        require(selector.exists(), 'P12 needs P11 selector')
    if not selector.exists():
        return
    require(nsh, 'P11 needs NSH=yes')
    require(selector.read_bytes() == b'1\n', 'invalid P11 selector')
    resources = root / 'apps/nsh/res/p11'
    entries = inventory(resources)
    for name in [*P11_ENTRIES, 'ui', 'documents']:
        file = resources / (name + '.tsx')
        require(file.is_file() and file.stat().st_size, f'missing P11 resource {name}')
    if compare_source:
        require(entries == inventory(Path('../../system/xwin/apps/nsh/res/p11')),
                'stale P11 resources')


def foot_policy(root, nsh, compare_source=False):
    executable = root / 'bin/foot'
    license_file = root / 'apps/foot/LICENSE'
    # A pre-port release can be rolled back. Never admit a partial install.
    if not executable.exists() and not license_file.exists() and not (nsh and compare_source):
        return
    require(nsh, 'Foot needs NSH=yes')
    require(executable.is_file() and executable.stat().st_size and executable.stat().st_mode & 1,
            'missing executable bin/foot')
    require(license_file.is_file() and license_file.stat().st_size, 'missing Foot LICENSE')
    if compare_source:
        require(digest(license_file) == digest(Path('../../system/xwin/apps/foot/LICENSE')),
                'stale Foot LICENSE')


def policy(root, nsh, compare_source=False, daily=True):
    foot_policy(root, nsh, compare_source)
    p11_policy(root, nsh, compare_source)
    commands = ['bin/wlsession', 'apps/ewwayd/ewwayd', 'apps/palette/palette']
    # Require the CLI on new builds without invalidating older rollback images.
    if compare_source or (root / 'bin/ewctl').exists():
        commands.append('bin/ewctl')
    if daily:
        commands += ['apps/daily/daily', 'apps/online/online']
    if nsh:
        commands += ['apps/nsh/wlnsh', 'apps/nsh/nsh', 'apps/gomoku/gomoku',
                     'apps/activity/activity', 'apps/xprocs/xprocs-classic']
        for path in ('nsh/res/App.tsx', 'nsh/res/gallery/App.tsx', 'nsh/res/runtime.js',
                     'nsh/res/compiler.js', 'nsh/res/api.js', 'nsh/res/desktop.js',
                     'activity/res/App.tsx', 'gomoku/res/App.tsx', 'xprocs/res/App.tsx'):
            require((root / 'apps' / path).is_file(), f'missing NSH resource {path}')
            require(not compare_source or
                    digest(root / 'apps' / path) == digest(Path('../../system/xwin/apps') / path),
                    f'stale NSH resource {path}')
    else:
        for name in ('nsh', 'gomoku', 'activity', 'xprocs/xprocs-classic', 'xprocs/res/App.tsx'):
            require(not (root / 'apps' / name).exists(), f'stale NSH entry {name}')
    for name in commands:
        p = root / name
        require(p.is_file() and p.stat().st_size and p.stat().st_mode & 1, f'missing executable {p}')


def build(args, dest):
    # x_sys writes to SDK/rootfs by convention. Isolate any existing build.
    p12 = getattr(args, 'p12', 'no') == 'yes'
    p15 = getattr(args, 'p15', 'no') == 'yes'
    p17 = getattr(args, 'p17', 'no') == 'yes'
    require(not p17 or p15, 'P17 needs P15=yes')
    require(not p15 or p12, 'P15 needs P12=yes')
    require(not p12 or args.nsh == 'yes', 'P12 needs NSH=yes')
    p11 = p12 or getattr(args, 'p11', 'no') == 'yes'
    require(not p11 or args.nsh == 'yes', 'P11 needs NSH=yes')
    sdk = Path(args.sdk).resolve()
    sdk.mkdir(parents=True, exist_ok=True)
    root = sdk / 'rootfs'
    require(not root.is_symlink(), 'unexpected SDK rootfs link')
    # Never let temporary-directory cleanup remove a saved SDK tree if
    # recovery itself fails (e.g. interrupted filesystem operations).
    tmp = Path(tempfile.mkdtemp(prefix='.wl-stage-', dir=sdk))
    old = Path(tmp) / 'saved'
    if root.exists():
        root.rename(old)
    try:
        subprocess.run([args.make, 'WAYLAND=yes', 'NSH=' + args.nsh, 'x_sys'],
                       check=True, close_fds=False)
        shutil.copy2('etc/wayland/init.rd', root / 'etc/init.rd')
        cap = Path('etc/basic/cap.json').read_text()
        require('"/bin/x/xsession"' in cap, 'missing X session capability')
        cap = ''.join(line.replace('"/bin/x/xsession"', '"/bin/wlsession"')
                      .replace('after auth', 'for fixed misa auto-login')
                      if '"/bin/x/xsession"' in line else line
                      for line in cap.splitlines(keepends=True))
        (root / 'etc/cap.json').write_text(cap)
        selector = root / 'etc/wayland-p11'
        require(not selector.exists() and not selector.is_symlink(), 'unexpected P11 selector')
        dpi = root / 'etc/wayland-p12'
        require(not dpi.exists() and not dpi.is_symlink(), 'unexpected P12 selector')
        resident = root / 'etc/wayland-p15'
        require(not resident.exists() and not resident.is_symlink(), 'unexpected P15 selector')
        interaction = root / 'etc/wayland-p17'
        require(not interaction.exists() and not interaction.is_symlink(), 'unexpected P17 selector')
        if p17:
            interaction.write_bytes(b'1\n')
        if p15:
            resident.write_bytes(b'1\n')
        if p12:
            dpi.write_bytes(b'1\n')
        if p11:
            selector.write_bytes(b'1\n')
        shutil.move(root, dest / 'rootfs')
    finally:
        if root.exists():
            shutil.rmtree(root)
        if old.exists():
            old.rename(root)
        tmp.rmdir()
    root = dest / 'rootfs'
    for p in (root, *root.rglob('*')):
        require(not p.is_symlink(), f'unexpected symlink {p}')
        mode = p.stat().st_mode
        p.chmod(mode | (0o555 if p.is_dir() or mode & 0o100 else 0o444))
    policy(root, args.nsh == 'yes', compare_source=True)


def guest_home(root, image, *, install=False):
    """Set and verify the session account's directory only inside a private disk."""
    account = [line.split(':') for line in (root / 'etc/passwd').read_text().splitlines()
               if line.startswith('misa:')]
    require(len(account) == 1 and account[0][3:4] == ['/home/misa'], 'unexpected session home')
    # EwokOS passwd records have gid before uid.
    gid, uid = map(int, account[0][1:3])
    require(1 < uid < 65536 and 1 < gid < 65536, 'invalid session identity')
    if install:
        commands = []
        for name in ('home', 'home/misa'):
            path = root / name
            require(not path.is_symlink(), f'unsafe home path {path}')
            if not path.exists():
                commands.append(f'mkdir /{name}')
            else:
                require(path.is_dir(), f'invalid home path {path}')
        for field, value in [('uid', uid), ('gid', gid), ('mode', '040750')]:
            commands.append(f'set_inode_field /home/misa {field} {value}')
        subprocess.run(['debugfs', '-w', '-f', '-', image], input='\n'.join(commands)+'\n',
                       text=True, stdout=subprocess.DEVNULL, check=True)
    # debugfs can exit successfully on a failed command. Read back the inode.
    info = subprocess.check_output(['debugfs', '-R', 'stat /home/misa', image], text=True)
    require(re.search(r'Type:\s+directory\s+Mode:\s+0750\b', info)
            and re.search(fr'User:\s+{uid}\s+Group:\s+{gid}\b', info),
            'invalid guest home owner or permissions')
    return {'uid': uid, 'gid': gid, 'mode': 0o750}


def manifest(dest, nsh, check_home=True, daily=True):
    root = dest / 'rootfs'
    files = inventory(root)
    permissions = modes(root)
    profile(root)
    policy(root, nsh == 'yes', daily=daily)
    for p in (root, *root.rglob('*')):
        bits = p.stat().st_mode
        require(bits & 4 and (not (p.is_dir() or bits & 0o100) or bits & 1),
                f'insufficient guest access {p}')
    image = dest / 'root.img'
    home = None
    sha = None
    if image.exists():
        if check_home:
            home = guest_home(root, image)
            permissions.setdefault('home', 0o755)
            permissions['home/misa'] = home['mode']
        subprocess.run(['e2fsck', '-fn', image], check=True)
        with tempfile.TemporaryDirectory(dir=dest) as tmp:
            # Unprivileged extraction cannot restore root ownership on / or
            # lost+found. Verify data and modes, not host ownership or times.
            result = subprocess.run(['debugfs', '-R', 'rdump / .', image.resolve()], cwd=tmp,
                                    text=True, stderr=subprocess.PIPE, check=True)
            for line in result.stderr.splitlines():
                if home and line in (
                        'rdump: Operation not permitted while changing ownership of .//home',
                        'rdump: Operation not permitted while changing ownership of .//home/misa'):
                    continue
                if not line.startswith('debugfs ') and line not in (
                        'rdump: Operation not permitted while changing ownership of ./',
                        'rdump: Operation not permitted while changing ownership of .//lost+found'):
                    raise RuntimeError(line)
            require(permissions == modes(Path(tmp)), 'image permissions differ from staged rootfs')
            actual = inventory(Path(tmp))
            require(actual == files, 'image contents differ from staged rootfs')
        sha = digest(image)
    data = dict(nsh=nsh, files=files, modes=permissions, image_sha256=sha)
    if daily:
        data['desktop_apps'] = 9
    if 'etc/wayland-p17' in files:
        data['p17'] = True
    if 'etc/wayland-p15' in files:
        data['p15'] = True
    if 'etc/wayland-p12' in files:
        data['p12'] = True
    if 'etc/wayland-p11' in files:
        data['p11_entries'] = P11_ENTRIES
    if home:
        data['guest_home'] = home
    return data


def seal(dest, nsh, check_home=True, daily=True):
    data = manifest(dest, nsh, check_home, daily=daily)
    (dest / 'manifest.json').write_text(json.dumps(data, indent=2, sort_keys=True) + '\n')
    print(f'Wayland {dest.name} NSH={nsh} files={len(data["files"])} image={data["image_sha256"]}')


def verify(dest):
    data = json.loads((dest / 'manifest.json').read_text())
    # P8 and earlier releases remain valid rollback targets. An image
    # built with the expanded app set must retain both executable bundles.
    actual = manifest(dest, data['nsh'], 'guest_home' in data, daily='desktop_apps' in data)
    if 'modes' not in data:  # Earlier manifests still require a mode match against the image.
        actual.pop('modes')
    require(data == actual, f'failed verification {dest}')
    print(f'Wayland verified {dest.resolve().name} NSH={data["nsh"]}')


def point(link, target):
    with tempfile.TemporaryDirectory(dir=link.parent) as tmp:
        new = Path(tmp) / 'link'
        new.symlink_to(target)
        os.replace(new, link)


def release_name(value):
    return isinstance(value, str) and re.fullmatch(r'(?:release|import)-[A-Za-z0-9_-]+', value)


def preflight(store, dest):
    """Check free space for the rootfs extraction used by verify(), not a new SD."""
    root = dest / 'rootfs'
    require(root.is_dir() and not root.is_symlink(), 'missing release tree')
    require(all(not (dest / name).is_symlink() for name in ('root.img', 'manifest.json')),
            'linked release artifacts')
    require((dest / 'manifest.json').is_file(), 'missing release manifest')
    require(not (dest / 'root.img').exists() or (dest / 'root.img').is_file(), 'invalid image')
    stats = os.statvfs(store)
    block = max(stats.f_frsize, 4096)
    need = 16 * 1024 * 1024
    count = 16
    if (dest / 'root.img').exists():
        for entry in root.rglob('*'):
            require(not entry.is_symlink(), 'linked release entry')
            need += max(block, (entry.stat().st_size + block - 1) // block * block)
            count += 1
    require(shutil.disk_usage(store).free >= need, f'insufficient update space, need {need} bytes')
    require(not stats.f_files or stats.f_favail >= count, 'insufficient update inodes')


def recover_switch(store):
    """The current pointer is the commit point. Repair an interrupted pair."""
    journal = store / 'switch.json'
    if not journal.exists():
        return
    require(journal.is_file() and not journal.is_symlink(), 'invalid switch journal')
    txn = json.loads(journal.read_text())
    old, new, prior = txn['old'], txn['new'], txn['prior']
    require(release_name(old) and release_name(new) and (prior is None or release_name(prior)),
            'invalid switch names')
    active = os.readlink(store / 'current')
    require(active in (old, new), 'unexpected active release during recovery')
    wanted = prior if active == old else old
    previous = store / 'previous'
    if wanted is None:
        if previous.is_symlink():
            previous.unlink()
    else:
        folder = store / wanted
        require(folder.is_dir() and not folder.is_symlink(), 'missing recovery release')
        if not previous.is_symlink() or os.readlink(previous) != wanted:
            point(previous, wanted)
    journal.unlink()


def switch(store, new, with_image):
    current, previous = store / 'current', store / 'previous'
    old = os.readlink(current)
    prior = os.readlink(previous) if previous.is_symlink() else None
    require(release_name(new) and release_name(old) and (not prior or release_name(prior)),
            'invalid release name')
    require(new != old, 'release already active')
    candidate = store / new
    require(candidate.is_dir() and not candidate.is_symlink(), 'missing release')
    require(with_image == (candidate / 'root.img').is_file(),
            'update changes published image layout')
    preflight(store, candidate)
    verify(candidate)
    # Write intent first. A failure before the last os.replace leaves the
    # verified running desktop selected; a later invocation can repair previous.
    with tempfile.TemporaryDirectory(dir=store) as tmp:
        intent = Path(tmp) / 'switch.json'
        intent.write_text(json.dumps(dict(old=old, new=new, prior=prior)))
        os.replace(intent, store / 'switch.json')
    try:
        point(previous, old)
        point(current, new)
    finally:
        recover_switch(store)
    print('Wayland selected', new, 'rollback', old)


def publish(args, store):
    current, previous = store / 'current', store / 'previous'
    recover_switch(store)
    for link in (current, previous):
        require(not link.exists() or link.is_symlink(), f'unmanaged pointer {link}')
        if link.is_symlink():
            require(link.resolve(strict=True).parent == store.resolve(), f'unmanaged release {link}')
    if args.target == 'wayland-prune':
        keep = {current.resolve(strict=True)}
        if previous.is_symlink():
            keep.add(previous.resolve(strict=True))
        for stale in store.glob('release-*'):
            if (not stale.is_symlink() and stale.resolve() not in keep
                    and (stale / 'manifest.json').is_file()):
                print('Pruning', stale)
                shutil.rmtree(stale)
        return
    tree = Path(f'build_{args.arch}_wayland')
    image = Path(f'root_{args.arch}_wayland.img')
    paths = {tree: 'rootfs', image: 'root.img', Path(f'wayland_{args.arch}.manifest.json'): 'manifest.json'}
    if args.target == 'wayland-verify':
        for path, name in paths.items():
            if (current / name).exists() or path.exists():
                require(path.is_symlink() and os.readlink(path) == str(current / name),
                        f'bad published link {path}')
        verify(current)
        return
    if args.target in ('wayland-update', 'wayland-rollback'):
        require(current.is_symlink(), 'no active desktop')
        for path, name in paths.items():
            if path.is_symlink() or path.exists() or (current / name).exists():
                require(path.is_symlink() and os.readlink(path) == str(current / name),
                        f'bad published link {path}')
        if args.target == 'wayland-update':
            new = args.release
            require(release_name(new) and new.startswith('release-'), 'invalid update release')
            # Never discard the last good rollback slot for a broken current.
            require(image.is_symlink() == (current / 'root.img').is_file(),
                    'incomplete current image layout')
            preflight(store, current)
            verify(current)
        else:
            require(previous.is_symlink(), 'no rollback release')
            new = os.readlink(previous)
        switch(store, new, image.is_symlink())
        return
    for path, name in paths.items():
        if path.is_symlink():
            require(os.readlink(path) == str(current / name), f'unexpected link {path}')
        elif path.exists():
            require(not current.exists() and path in (tree, image), f'unmanaged output {path}')
    dest = Path(tempfile.mkdtemp(prefix='release-', dir=store))
    try:
        build(args, dest)
        if args.target == 'wayland-sd' or image.exists():
            subprocess.run(['mke2fs', '-q', '-F', '-t', args.fs, '-b', '4096', '-I', '128',
                            '-d', dest / 'rootfs', dest / 'root.img', '1024M'], check=True)
            guest_home(dest / 'rootfs', dest / 'root.img', install=True)
        seal(dest, args.nsh)
    except BaseException:
        shutil.rmtree(dest)
        raise
    # Import a pre-P5 installation once. Keep originals until verification succeeds.
    if not current.exists() and (tree.exists() or image.exists()):
        require(tree.is_dir(), 'cannot import standalone image without rootfs')
        old = Path(tempfile.mkdtemp(prefix='import-', dir=store))
        try:
            tree.rename(old / 'rootfs')
            if image.exists():
                image.rename(old / 'root.img')
            seal(old, 'yes' if (old / 'rootfs/apps/nsh/wlnsh').exists() else 'no', check_home=False, daily=False)
            point(current, old.name)
        except BaseException:
            for path, name in paths.items():
                if (old / name).exists() and path in (tree, image):
                    (old / name).rename(path)
            raise
    for path, name in paths.items():
        if not path.is_symlink() and (dest / name).exists():
            point(path, current / name)
    if current.exists():
        point(previous, os.readlink(current))
    point(current, dest.name)
    print('Wayland published', dest)


def main():
    args = argparse.ArgumentParser()
    args.add_argument('target', choices=('wayland', 'wayland-sd', 'wayland-verify', 'wayland-update', 'wayland-rollback', 'wayland-prune'))
    for name in ('arch', 'fs', 'sdk', 'nsh', 'make'):
        args.add_argument('--' + name, required=True)
    args.add_argument('--release', default=os.environ.get('WAYLAND_RELEASE', ''))
    args.add_argument('--p17', choices=('yes', 'no'), default='no')
    args.add_argument('--p15', choices=('yes', 'no'), default='no')
    args.add_argument('--p12', choices=('yes', 'no'), default='no')
    args.add_argument('--p11', choices=('yes', 'no'), default='no')
    flags = os.environ.get('MAKEFLAGS', '').split(' ', 1)[0]
    if not flags.startswith('--') and any(f in flags for f in 'nqt'):
        return
    opts = args.parse_args()
    store = Path('.wayland-' + opts.arch)
    store.mkdir(exist_ok=True)
    with (store / 'lock').open('a') as lock:
        fcntl.flock(lock, fcntl.LOCK_EX)
        publish(opts, store)


if __name__ == '__main__':
    main()
