"""Stage native Wayland rootfs, validate it, and atomically select a release."""
import argparse
import fcntl
import hashlib
import json
import os
from pathlib import Path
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


def policy(root, nsh, compare_source=False):
    commands = ['bin/wlsession', 'apps/ewwayd/ewwayd', 'apps/palette/palette']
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


def manifest(dest, nsh):
    root = dest / 'rootfs'
    files = inventory(root)
    permissions = modes(root)
    profile(root)
    policy(root, nsh == 'yes')
    for p in (root, *root.rglob('*')):
        bits = p.stat().st_mode
        require(bits & 4 and (not (p.is_dir() or bits & 0o100) or bits & 1),
                f'insufficient guest access {p}')
    image = dest / 'root.img'
    sha = None
    if image.exists():
        subprocess.run(['e2fsck', '-fn', image], check=True)
        with tempfile.TemporaryDirectory(dir=dest) as tmp:
            # Unprivileged extraction cannot restore root ownership on / or
            # lost+found. Verify data and modes, not host ownership or times.
            result = subprocess.run(['debugfs', '-R', 'rdump / .', image.resolve()], cwd=tmp,
                                    text=True, stderr=subprocess.PIPE, check=True)
            for line in result.stderr.splitlines():
                if not line.startswith('debugfs ') and line not in (
                        'rdump: Operation not permitted while changing ownership of ./',
                        'rdump: Operation not permitted while changing ownership of .//lost+found'):
                    raise RuntimeError(line)
            require(permissions == modes(Path(tmp)), 'image permissions differ from staged rootfs')
            actual = inventory(Path(tmp))
            require(actual == files, 'image contents differ from staged rootfs')
        sha = digest(image)
    return dict(nsh=nsh, files=files, modes=permissions, image_sha256=sha)


def seal(dest, nsh):
    data = manifest(dest, nsh)
    (dest / 'manifest.json').write_text(json.dumps(data, indent=2, sort_keys=True) + '\n')
    print(f'Wayland {dest.name} NSH={nsh} files={len(data["files"])} image={data["image_sha256"]}')


def verify(dest):
    data = json.loads((dest / 'manifest.json').read_text())
    actual = manifest(dest, data['nsh'])
    if 'modes' not in data:  # Earlier manifests still require a mode match against the image.
        actual.pop('modes')
    require(data == actual, f'failed verification {dest}')
    print(f'Wayland verified {dest.resolve().name} NSH={data["nsh"]}')


def point(link, target):
    with tempfile.TemporaryDirectory(dir=link.parent) as tmp:
        new = Path(tmp) / 'link'
        new.symlink_to(target)
        os.replace(new, link)


def publish(args, store):
    current, previous = store / 'current', store / 'previous'
    for link in (current, previous):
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
    if args.target == 'wayland-rollback':
        verify(previous)
        old, new = os.readlink(current), os.readlink(previous)
        point(current, new)
        point(previous, old)
        print('Wayland restored', new)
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
            seal(old, 'yes' if (old / 'rootfs/apps/nsh/wlnsh').exists() else 'no')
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
    args.add_argument('target', choices=('wayland', 'wayland-sd', 'wayland-verify', 'wayland-rollback', 'wayland-prune'))
    for name in ('arch', 'fs', 'sdk', 'nsh', 'make'):
        args.add_argument('--' + name, required=True)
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
