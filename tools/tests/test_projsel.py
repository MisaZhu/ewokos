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
PROJECTS = Path(__file__).resolve().parents[2] / "projects"

# Same shape as `make -C projects list_deps`: app needs gl + ui, gl needs base.
DEPS = "app:gl,ui gl:base"
NAMES = ["base", "gl", "ui", "app", "other"]


def run_selector(projects):
    return run_menu(["-r", str(projects), "demo"], b"\r \r")


def run_menu(args, keys):
    master, slave = pty.openpty()
    try:
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 24, 100, 0, 0))
        # projsel opens /dev/tty, so give the child a controlling terminal.
        with subprocess.Popen(
            ["/bin/bash", str(SELECTOR)] + args,
            stdin=slave,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            start_new_session=True,
            preexec_fn=lambda: fcntl.ioctl(0, termios.TIOCSCTTY, 0),
        ) as child:
            try:
                screen = bytearray()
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


class DependencySelectionTests(unittest.TestCase):
    def pick(self, keys, extra=()):
        screen, stdout, stderr, returncode = run_menu(
            list(extra) + ["-D", DEPS] + NAMES, keys
        )
        self.assertEqual(stderr, b"")
        self.assertEqual(returncode, 0)
        return screen, stdout

    def test_picking_selects_transitive_dependencies(self):
        # cursor to app (row 3), toggle, confirm
        screen, stdout = self.pick(b"jjj \r")
        self.assertEqual(stdout, b"base gl ui app\n")
        # frames end in ESC[J; the exit wipe adds one more after the last frame
        last = screen.rsplit(b"\x1b[J", 3)[-3]
        for row in (b"[+] base", b"[+] gl", b"[+] ui", b"[x] app", b"[ ] other"):
            self.assertIn(row, last)
        self.assertIn(b"4/5 selected, 3 as dependency [+]", last)
        self.assertIn(b"(+ base gl ui: needed by app)", last)

    def test_unpicking_releases_dependencies(self):
        # pick app, unpick it, then pick other: nothing of app's is left
        screen, stdout = self.pick(b"jjj  j \r")
        self.assertEqual(stdout, b"other\n")
        self.assertIn(b"(- base gl ui: no longer needed)", screen)

    def test_needed_dependency_cannot_be_cleared(self):
        # pick app, go up to gl, pick it explicitly and unpick it again
        screen, stdout = self.pick(b"jjj kk  \r")
        self.assertEqual(stdout, b"base gl ui app\n")
        self.assertIn(b"(gl stays: needed by app)", screen)

    def test_explicit_pick_survives_its_dependent(self):
        # pick app and gl, then unpick app: gl (and its base) remain
        _, stdout = self.pick(b"jjj kk jj \r")
        self.assertEqual(stdout, b"base gl\n")

    def test_invert_keeps_dependencies(self):
        # pick base, invert: gl/ui/app/other picked, base pulled back in by gl
        _, stdout = self.pick(b" i\r")
        self.assertEqual(stdout, b"base gl ui app other\n")

    def test_saved_selection_holds_picks_only(self):
        with tempfile.TemporaryDirectory() as directory:
            saved = Path(directory) / "projs.last"
            _, stdout = self.pick(b"jjj \r", extra=["-s", str(saved)])
            self.assertEqual(stdout, b"base gl ui app\n")
            self.assertEqual(saved.read_text(), "app\n")
            # restored: dependencies derived again, and still released
            screen, stdout = self.pick(b"\r", extra=["-s", str(saved)])
            self.assertEqual(stdout, b"base gl ui app\n")
            self.assertIn(b"[+] gl", screen)
            _, stdout = self.pick(b"jjj j \r", extra=["-s", str(saved)])
            self.assertEqual(stdout, b"other\n")

    def test_unknown_names_and_no_deps_are_ignored(self):
        _, stdout, stderr, returncode = run_menu(
            ["-D", "app:gone,gl ghost:base junk"] + NAMES, b"jjj \r"
        )
        self.assertEqual((stdout, stderr, returncode), (b"gl app\n", b"", 0))
        _, stdout, stderr, returncode = run_menu(["-D", ""] + NAMES, b"jjj \r")
        self.assertEqual((stdout, stderr, returncode), (b"app\n", b"", 0))

    @unittest.skipUnless((PROJECTS / "Makefile").is_file(), "projects submodule absent")
    def test_list_deps_matches_list_dirs(self):
        def make(goal):
            return subprocess.run(
                ["make", "--no-print-directory", "-C", str(PROJECTS), goal],
                check=True, capture_output=True, text=True,
            ).stdout.split()

        dirs = make("list_dirs")
        deps = make("list_deps")
        self.assertTrue(deps)
        for token in deps:
            name, _, needs = token.partition(":")
            self.assertIn(name, dirs)
            self.assertTrue(needs)
            for need in needs.split(","):
                self.assertIn(need, dirs)


if __name__ == "__main__":
    unittest.main()
