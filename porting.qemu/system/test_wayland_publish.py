"""Run with python3 -B test_wayland_publish.py. Only temporary fixtures change."""
import json
import os
import shutil
import subprocess
from pathlib import Path
import tempfile
from types import SimpleNamespace
import unittest
from unittest.mock import patch

import wayland_publish as wl


class ReleaseTest(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.addCleanup(os.chdir, Path.cwd())
        os.chdir(folder.name)
        self.store = Path('.wayland-test')
        self.store.mkdir()
        self.current = self.store / 'current'
        self.previous = self.store / 'previous'
        Path('etc/basic').mkdir(parents=True)
        Path('etc/wayland').mkdir()
        Path('etc/basic/cap.json').write_text('{"rules":[{"cmd":"/bin/x/xsession"}]}')
        Path('etc/wayland/init.rd').write_text('@/bin/wlsession')
        self.sdk = Path('sdk/rootfs')
        self.sdk.mkdir(parents=True)
        (self.sdk / 'untouched').write_text('original')
        Path('Makefile').write_text(
            'x_sys:\n\t@mkdir -p sdk/rootfs/etc\n'
            '\t@for p in bin/wlsession bin/ewctl apps/ewwayd/ewwayd apps/palette/palette apps/daily/daily apps/online/online; do '
            'mkdir -p sdk/rootfs/$$(dirname $$p); echo app >sdk/rootfs/$$p; '
            'chmod 755 sdk/rootfs/$$p; done\n')

    def test_interaction_profile(self):
        with self.assertRaisesRegex(RuntimeError, 'P17 needs P15'):
            wl.build(SimpleNamespace(p17='yes', p15='no'), Path('.'))
        flag = Path('etc/wayland-p17')
        flag.write_bytes(b'0\n')
        with self.assertRaisesRegex(RuntimeError, 'invalid P17'):
            wl.p11_policy(Path('.'), True)
        flag.write_bytes(b'1\n')
        with self.assertRaisesRegex(RuntimeError, 'P17 needs P15 selector'):
            wl.p11_policy(Path('.'), True)

    def test_resident_profile(self):
        with self.assertRaisesRegex(RuntimeError, 'P15 needs P12'):
            wl.build(SimpleNamespace(p15='yes', p12='no', nsh='yes'), Path('.'))
        with self.assertRaisesRegex(RuntimeError, 'P12 needs NSH'):
            wl.build(SimpleNamespace(p15='yes', p12='yes', nsh='no'), Path('.'))
        flag = Path('etc/wayland-p15')
        flag.write_bytes(b'0\n')
        with self.assertRaisesRegex(RuntimeError, 'invalid P15'):
            wl.p11_policy(Path('.'), True)
        flag.write_bytes(b'1\n')
        with self.assertRaisesRegex(RuntimeError, 'P15 needs P12 selector'):
            wl.p11_policy(Path('.'), True)

    def publish(self, target='wayland'):
        wl.publish(SimpleNamespace(target=target, arch='test', sdk='sdk', make='make', nsh='no'), self.store)

    @unittest.skipUnless(all(shutil.which(x) for x in ('debugfs', 'mke2fs', 'e2fsck')),
                         'guest ownership checks require e2fsprogs')
    def test_guest_home(self):
        self.publish()
        dest = self.current.resolve()
        root, image = dest / 'rootfs', dest / 'root.img'
        (root / 'etc/passwd').write_text('misa:107:102:/home/misa:/bin/shell:\n')
        home = root / 'home/misa'
        for existing in (False, True):
            if existing:
                (home / 'wlp8').mkdir(parents=True)
                (home / 'wlp8/test').write_text('unchanged')
            modes = wl.modes(root)
            subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096',
                            '-I', '128', '-d', root, image, '32M'], check=True)
            wl.guest_home(root, image, install=True)
            self.assertEqual(modes, wl.modes(root))
            self.assertEqual(home.exists(), existing)
            data = wl.manifest(dest, 'no')
            self.assertEqual(data['guest_home'], {'uid': 102, 'gid': 107, 'mode': 0o750})
            subprocess.run(['debugfs', '-w', '-R', 'set_inode_field /home/misa uid 501', image],
                           check=True)
            with self.assertRaisesRegex(RuntimeError, 'invalid guest home'):
                wl.manifest(dest, 'no')

    def test_foot_install_and_rollback(self):
        root = self.sdk
        wl.foot_policy(root, True)  # older manifest without Foot
        with self.assertRaisesRegex(RuntimeError, 'missing executable bin/foot'):
            wl.foot_policy(root, True, compare_source=True)
        binary = root / 'bin/foot'
        binary.parent.mkdir()
        binary.write_bytes(b'foot')
        binary.chmod(0o755)
        with self.assertRaisesRegex(RuntimeError, 'missing Foot LICENSE'):
            wl.foot_policy(root, True)
        license_file = root / 'apps/foot/LICENSE'
        license_file.parent.mkdir(parents=True)
        license_file.write_text('MIT')
        wl.foot_policy(root, True)
        with self.assertRaisesRegex(RuntimeError, 'Foot needs NSH'):
            wl.foot_policy(root, False)
        binary.chmod(0o644)
        with self.assertRaisesRegex(RuntimeError, 'missing executable bin/foot'):
            wl.foot_policy(root, True)

    def test_p11_opt_in(self):
        self.publish()
        selected = self.current.resolve()
        root = selected / 'rootfs'
        flag = root / 'etc/wayland-p11'
        self.assertFalse(flag.exists())
        with self.assertRaisesRegex(RuntimeError, 'P11 needs NSH'):
            wl.publish(SimpleNamespace(target='wayland', arch='test', sdk='sdk', make='make',
                                       nsh='no', p11='yes'), self.store)
        self.assertEqual(self.current.resolve(), selected)
        flag.write_bytes(b'1')
        with self.assertRaisesRegex(RuntimeError, 'invalid P11 selector'):
            wl.p11_policy(root, True)
        flag.write_bytes(b'1\n')
        resources = root / 'apps/nsh/res/p11'
        resources.mkdir(parents=True)
        for key in wl.P11_ENTRIES:
            (resources / (key + '.tsx')).write_text(key)
        with self.assertRaisesRegex(RuntimeError, 'missing P11 resource ui'):
            wl.p11_policy(root, True)
        (resources / 'ui.tsx').write_text('ui')
        with self.assertRaisesRegex(RuntimeError, 'missing P11 resource documents'):
            wl.p11_policy(root, True)
        (resources / 'documents.tsx').write_text('documents')
        wl.p11_policy(root, True)

    def test_p12_requires_nsh_and_p11(self):
        self.publish()
        old = self.current.resolve()
        with self.assertRaisesRegex(RuntimeError, 'P12 needs NSH'):
            wl.publish(SimpleNamespace(target='wayland', arch='test', sdk='sdk', make='make',
                                       nsh='no', p12='yes'), self.store)
        self.assertEqual(self.current.resolve(), old)
        root = old / 'rootfs'
        flag = root / 'etc/wayland-p12'
        self.assertFalse(flag.exists())
        flag.write_bytes(b'1')
        with self.assertRaisesRegex(RuntimeError, 'invalid P12 selector'):
            wl.p11_policy(root, True)
        flag.write_bytes(b'1\n')
        with self.assertRaisesRegex(RuntimeError, 'P12 needs P11 selector'):
            wl.p11_policy(root, True)

    def test_previous_release(self):
        self.publish()
        old = self.current.resolve()
        for name in ('daily', 'online'):
            (old / f'rootfs/apps/{name}/{name}').unlink()
        with self.assertRaisesRegex(RuntimeError, 'missing executable'):
            wl.verify(old)
        # The P8 manifest predates the two application bundles.
        wl.seal(old, 'no', daily=False)
        self.publish()
        self.publish('wayland-rollback')
        self.assertEqual(old, self.current.resolve())
        self.publish('wayland-verify')

    def update(self, name):
        wl.publish(SimpleNamespace(target='wayland-update', arch='test', release=name), self.store)

    def test_update(self):
        self.publish()
        first = os.readlink(self.current)
        self.publish()
        second = os.readlink(self.current)
        self.publish()
        third = os.readlink(self.current)
        for name in ('', '../'+first, first+'/rootfs', 'current', 'release-lost'):
            with self.assertRaises(RuntimeError):
                self.update(name)
        with patch.object(wl.shutil, 'disk_usage', return_value=SimpleNamespace(free=0)):
            with self.assertRaisesRegex(RuntimeError, 'insufficient update space'):
                self.update(first)
        real = os.replace

        def fail(src, dst):
            if dst == self.current:
                raise OSError('injected switch failure')
            return real(src, dst)

        with patch.object(wl.os, 'replace', side_effect=fail):
            with self.assertRaisesRegex(OSError, 'injected switch failure'):
                self.update(first)
        self.assertEqual((os.readlink(self.current), os.readlink(self.previous)), (third, second))
        self.assertFalse((self.store/'switch.json').exists())
        self.update(first)
        self.assertEqual((os.readlink(self.current), os.readlink(self.previous)), (first, third))
        self.publish('wayland-rollback')
        self.assertEqual((os.readlink(self.current), os.readlink(self.previous)), (third, first))

    def test_switch_interruption(self):
        self.publish()
        first = os.readlink(self.current)
        self.publish()
        second = os.readlink(self.current)
        journal = self.store/'switch.json'
        intent = json.dumps(dict(old=second, new=first, prior=first))
        # Interrupted before current changed. Recover the previous slot.
        wl.point(self.previous, second)
        journal.write_text(intent)
        self.publish('wayland-verify')
        self.assertFalse(journal.exists())
        self.assertEqual(os.readlink(self.previous), first)
        # Interrupted after current changed. Finish the matching rollback slot.
        wl.point(self.current, first)
        journal.write_text(intent)
        self.publish('wayland-verify')
        self.assertFalse(journal.exists())
        self.assertEqual(os.readlink(self.previous), second)

    def test_publish(self):
        self.publish()
        first = self.current.resolve()
        self.publish()
        second = self.current.resolve()
        self.assertEqual(first, self.previous.resolve())
        self.publish('wayland-verify')
        self.assertFalse((first / 'rootfs/untouched').exists())
        with self.assertRaises(FileNotFoundError):
            Path('etc/wayland/init.rd').unlink()
            self.publish()
        self.assertEqual((self.sdk / 'untouched').read_text(), 'original')
        self.assertEqual(second, self.current.resolve())
        exe = first / 'rootfs/bin/wlsession'
        exe.chmod(0o644)
        with self.assertRaises(RuntimeError):
            self.publish('wayland-rollback')
        self.assertEqual(second, self.current.resolve())
        exe.chmod(0o755)
        manifest = first / 'manifest.json'
        saved = manifest.read_text()
        manifest.write_text(saved.replace('bin/wlsession', 'bin/wrong'))
        with self.assertRaises(RuntimeError):
            self.publish('wayland-rollback')
        manifest.write_text(saved)
        self.publish('wayland-rollback')
        self.assertEqual(first, self.current.resolve())
        self.publish('wayland-prune')
        self.assertTrue(first.is_dir() and second.is_dir())


if __name__ == '__main__':
    unittest.main()
