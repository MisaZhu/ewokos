"""Run with python3 tools/tests/test_projsel.py on a POSIX host."""

import fcntl
import os
import pty
import select
import struct
import subprocess
import tempfile
import termios
import time
import unittest
from pathlib import Path


SELECTOR = Path(__file__).resolve().parents[1] / "projsel.sh"


def run_selector(projects):
    master, slave = pty.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
        # projsel opens /dev/tty, so give the child a controlling terminal.
        with subprocess.Popen(
            ["/bin/bash", str(SELECTOR), "-r", str(projects), "demo"],
            stdin=slave,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            start_new_session=True,
            preexec_fn=lambda: fcntl.ioctl(0, termios.TIOCSCTTY, 0),
        ) as child:
            try:
                screen = bytearray()
                keys = b"\r \r"  # Try confirming empty, then select and confirm.
                deadline = time.monotonic() + 5
                while not screen.endswith(b"\x1b[?25h"):
                    remaining = deadline - time.monotonic()
                    if remaining <= 0 or not select.select([master], [], [], remaining)[0]:
                        raise AssertionError(f"Timed out waiting for projsel: {screen!r}")
                    screen.extend(os.read(master, 4096))
                    if keys and screen.endswith(b"\x1b[J"):
                        os.write(master, keys)
                        keys = b""
                stdout, stderr = child.communicate(timeout=5)
                return bytes(screen), stdout, stderr, child.returncode
            finally:
                if child.poll() is None:
                    child.kill()
    finally:
        os.close(slave)
        os.close(master)


class ProjectSelectorTests(unittest.TestCase):
    def test_readme_description_is_literal(self):
        with tempfile.TemporaryDirectory() as directory:
            projects = Path(directory)
            project = projects / "demo"
            project.mkdir()
            for description in ("100% ready", "format %s with %%", r"C:\new\tools"):
                with self.subTest(description=description):
                    (project / "README.md").write_text(
                        f"# demo — {description}\n", encoding="utf-8"
                    )

                    screen, stdout, stderr, returncode = run_selector(projects)

                    first_frame = screen.split(b"\x1b[J", 1)[0]
                    self.assertIn(
                        b"\x1b[7m  > [ ] demo  " + description.encode(), first_frame
                    )
                    self.assertIn("\x1b[0m│\r\n".encode(), first_frame)
                    self.assertTrue(first_frame.endswith("┘".encode()))
                    self.assertIn(
                        b"\x1b[1mnothing selected - space toggles, a selects all\x1b[0m",
                        screen,
                    )
                    self.assertEqual(stderr, b"")
                    self.assertEqual(returncode, 0)
                    self.assertEqual(stdout, b"demo\n")


if __name__ == "__main__":
    unittest.main()
