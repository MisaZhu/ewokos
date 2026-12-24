"""Update and rollback sealed releases in a private store, booting each selection."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

from test_wayland_native import PORT, boot_image
from test_wayland_p17_keys import Seat


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    # A live editor verifies usable input and NSH after every selection.
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    start = s.key('ctrl', 'alt', 'y')
    if work.name == 'p20':
        s.wait('P20_MENU open', start)
        s.wait('P20_SESSION op=1 ok=1', s.key('1'))
    elif 'P20_MENU open' in s.log()[start:]:
        raise RuntimeError('Expected previous desktop')
    s.shot(work.name)


def clone(source, dest):
    if sys.platform == 'darwin':
        # Reflinks are independent copies, including on corruption tests.
        try:
            subprocess.run(['cp', '-cR', source, dest], check=True)
            return
        except subprocess.CalledProcessError:
            if dest.is_dir():
                shutil.rmtree(dest)
    shutil.copytree(source, dest, symlinks=True)


def run(args, tmp):
    base = args.output.resolve()
    store = tmp/'.wayland-aarch64'
    store.mkdir()
    old, new = store/'release-old', store/'release-new'
    clone(args.previous.resolve(strict=True), old)
    clone(args.release.resolve(strict=True), new)
    active = store/'current'
    previous = store/'previous'
    active.symlink_to(old.name)
    for name, item in [('root_aarch64_wayland.img', 'root.img'),
                       ('build_aarch64_wayland', 'rootfs'),
                       ('wayland_aarch64.manifest.json', 'manifest.json')]:
        (tmp/name).symlink_to(Path(store.name)/'current'/item)

    def select(target, reject=False):
        result = subprocess.run(
            [sys.executable, '-B', PORT/'system/wayland_publish.py', 'wayland-'+target,
             '--arch', 'aarch64', '--fs', 'ext3', '--sdk', 'unused', '--nsh', 'yes',
             '--make', 'make', '--release', new.name], cwd=tmp, text=True,
            stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
            env=dict(os.environ, MAKEFLAGS=''))
        if reject:
            if not result.returncode or 'failed verification' not in result.stdout:
                raise RuntimeError(result.stdout)
        elif result.returncode:
            raise RuntimeError(result.stdout)

    def boot(case, expected):
        if active.resolve(strict=True) != expected:
            raise RuntimeError('Release mismatch')
        args.output = base/case
        work = tmp/case
        work.mkdir()
        boot_image(args, work, exercise, tmp/'root_aarch64_wayland.img', snapshot=True)

    select('verify')
    boot('p19', old)
    artifact = new/'manifest.json'
    original = artifact.read_bytes()
    bad = original.replace(b'"desktop_apps": 9', b'"desktop_apps": 0')
    if bad == original:
        raise RuntimeError('Expected P20 release manifest')
    artifact.write_bytes(bad)
    select('update', reject=True)
    if active.resolve() != old or previous.is_symlink():
        raise RuntimeError('Failed update mutated selectors')
    artifact.write_bytes(original)
    print('PASS verified P19 boot, damaged candidate rejected, selectors preserved')
    select('update')
    if previous.resolve(strict=True) != old:
        raise RuntimeError('Missing rollback target')
    boot('p20', new)
    select('rollback')
    if previous.resolve(strict=True) != new:
        raise RuntimeError('Missing rolled-back release')
    boot('rollback', old)
    select('verify')
    print('PASS verified P20 update and session save, P19 rollback boot and editor')


if __name__ == '__main__':
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--previous', type=Path, required=True, help='Sealed P19 release directory')
    p.add_argument('--release', type=Path, default=PORT/'system/.wayland-aarch64/current')
    p.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    p.add_argument('--output', type=Path, required=True)
    p.add_argument('--timeout', type=int, default=40)
    p.add_argument('--hvf', action='store_true')
    # Keep the build tree group for unprivileged debugfs extraction on macOS.
    with tempfile.TemporaryDirectory(dir=PORT) as folder:
        run(p.parse_args(), Path(folder))
