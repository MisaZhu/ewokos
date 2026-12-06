"""Run with python3 tools/tests/test_virt_dmg_launcher.py /path/to/EwokOS-Virt.app."""

import os
import pty
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


APP = None


class DmgLauncherTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        if APP is None:
            raise unittest.SkipTest("a packaged EwokOS-Virt.app is required")
        cls.contents = APP / "Contents"

    def check_launch(self, hvf_support, machine, cpu):
        with tempfile.TemporaryDirectory() as directory:
            scratch = Path(directory)
            contents = scratch / "EwokOS Test.app/Contents"
            (contents / "MacOS").mkdir(parents=True)
            (contents / "Resources").mkdir()
            launcher = contents / "MacOS/EwokOS-Virt"
            shutil.copy2(self.contents / "MacOS/EwokOS-Virt", launcher)
            shutil.copy2(self.contents / "Resources/ewokos-launch.sh", contents / "Resources")

            # Capture arguments for either bundled or PATH QEMU lookup.
            bundled_qemu = contents / "MacOS/qemu-system-aarch64"
            for binary in (bundled_qemu, scratch / "qemu-system-aarch64"):
                binary.write_text(
                    "#!/bin/bash\nprintf '%s\\n' \"$@\"\n", encoding="utf-8"
                )
                binary.chmod(0o755)

            # Avoid touching the real user's persistent disk image.
            setup = scratch / "bash-env"
            setup.write_text(
                'mkdir() { :; }\ncp() { :; }\n'
                'sysctl() { printf \'%s\\n\' "$EWOKOS_TEST_HVF"; }\n',
                encoding="utf-8",
            )
            master, slave = pty.openpty()
            try:
                result = subprocess.run(
                    [str(launcher)],
                    stdin=slave,
                    capture_output=True,
                    text=True,
                    timeout=5,
                    env={
                        **os.environ,
                        "BASH_ENV": str(setup),
                        "EWOKOS_TEST_HVF": hvf_support,
                        "PATH": f"{scratch}:/usr/bin:/bin",
                    },
                )
            finally:
                os.close(slave)
                os.close(master)

            self.assertEqual(result.returncode, 0, result.stderr)
            args = result.stdout.splitlines()
            self.assertEqual(args[args.index("-M") + 1], machine)
            self.assertEqual(args[args.index("-cpu") + 1], cpu)

    def test_launcher_shell_syntax(self):
        # Terminal launches exec QEMU before Bash parses the Finder error path.
        result = subprocess.run(
            ["/bin/bash", "-n", str(self.contents / "Resources/ewokos-launch.sh")],
            capture_output=True, text=True, timeout=5,
        )
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_hvf_boot_arguments(self):
        self.check_launch("1", "virt,highmem=on,gic-version=3,accel=hvf", "host")

    def test_tcg_boot_arguments(self):
        self.check_launch("0", "virt,highmem=on,gic-version=3,accel=tcg", "max")


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit(__doc__)
    APP = Path(sys.argv.pop(1)).resolve()
    unittest.main()
