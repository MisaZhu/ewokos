"""Import a P8 theme, pin Media (bit 15), and re-open it from the Dock after restart."""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import W, H, click, qmp
from test_wayland_native import boot_image

HOME = "/home/misa/.ewwayd-shell-v"
OLD = "EW1:11110001\n"


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout

    def wait(marker, count=1):
        while time.monotonic() < deadline and proc.poll() is None:
            if (work / "serial.log").read_text(errors="replace").count(marker) >= count:
                return
            time.sleep(.1)
        raise TimeoutError(marker)

    wait("EWWAYD_READY")
    wait("SHELL_PREFS_LOADED")
    click(proc, (94, 20))
    click(proc, (52, 490))
    wait("SHELL_PAGE 3")
    click(proc, (278, 222))
    wait("SHELL_PIN 15 1")
    wait("SHELL_PREFS_SAVED")
    qmp(proc, "screendump", filename=str(work / "online.png"), format="png")
    time.sleep(1)
    qmp(proc, "system_reset")
    wait("EWWAYD_READY", 2)
    wait("SHELL_PREFS_LOADED", 2)
    click(proc, (W//2-175, H-50))
    wait("ONLINE_READY media")
    wait("SHELL_WINDOW 15 1 ")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=PORT / "system/root_aarch64_wayland.img")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=75)
    parser.add_argument("--output", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work / "private.img"
        shutil.copyfile(args.image, disk)
        (work / "v1").write_text(OLD)
        subprocess.run(["debugfs", "-w", "-f", "-", disk], cwd=work, check=True, text=True,
                       input=f"write v1 {HOME}1\nset_inode_field {HOME}1 uid 100\n"
                             f"set_inode_field {HOME}1 gid 100\n", stdout=subprocess.DEVNULL)
        boot_image(args, work, exercise, disk, snapshot=False)
        for version, expected in ((1, OLD), (2, "EW2:11110000000000011\n")):
            saved = subprocess.check_output(["debugfs", "-R", f"cat {HOME}{version}", disk], text=True)
            if saved != expected:
                raise RuntimeError(f"Unexpected v{version} preferences {saved!r}")
        print("PASS P8 theme import, P9 pin persistence, Dock launch and P8 rollback data")
