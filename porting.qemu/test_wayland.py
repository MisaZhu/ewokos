"""Exercise Wayland sync, SCM_RIGHTS shared pixels and XWin output under QEMU.

Build the AArch64 virt X image with WAYLAND=yes first. Only a temporary copy
of its rootfs is modified. Use --output DIR for the guest log and screenshot.
"""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

import test_desktop as desktop

PORT = Path(__file__).resolve().parent
SOCKET = PORT.parent / "system/network/libs/socket"
MARKERS = ("wlshmtest: PASS", "EWWAYD_READY", "EWWAYD_NEGATIVE_OK",
           "EWWAYD_SYNC_OK", "EWWAYD_FRAME_OK")


def prepare(root, multi=False):
    if not (root / "apps/ewwayd/ewwayd").is_file():
        raise RuntimeError("Rebuild the X image with WAYLAND=yes")
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/drivers/xserverd" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    subprocess.run(["make", "-C", SOCKET, "ARCH=aarch64", "HW=virt",
                    "aarch64/wlshmtest"], check=True)
    target = root / "bin/wlshmtest"
    shutil.copy2(SOCKET / "aarch64/wlshmtest", target)
    target.chmod(0o755)
    clients = ('"/bin/bgrun /apps/ewwayd/ewwayd client" "/bin/sleep 2" '
               '"/apps/ewwayd/ewwayd client 2" "/apps/ewwayd/ewwayd client 3"'
               if multi else '"/apps/ewwayd/ewwayd client"')
    command = ('@/bin/session -t /dev/tty0 /bin/wlshmtest '
               '"/apps/ewwayd/ewwayd negative" ' + clients)
    if len(command) >= 256:
        raise ValueError("session command too long")
    init.write_text(profile.replace(session, "") +
                    '\n@/bin/sleep 4\n@/bin/bgrun /apps/ewwayd/ewwayd\n'
                    '@/bin/sleep 2\n' + command + '\n')


def pattern(ppm):
    """Find the top colour boundary, then check all four quadrant interiors."""
    magic, dimensions, maximum, rgb = ppm.split(b"\n", 3)
    width, height = map(int, dimensions.split())
    if magic != b"P6" or maximum != b"255" or len(rgb) != width * height * 3:
        raise ValueError("Unexpected QMP PPM image")
    tl, tr, bl, br = map(bytes.fromhex, ("18bad0", "fd8050", "6554ce", "fad254"))
    edge = tl * 16 + tr * 16
    start = 0
    while True:
        pos = rgb.find(edge, start)
        if pos < 0:
            return False
        start = pos + 1
        y, x = divmod(pos // 3 + 16, width)
        if pos % 3 or not (160 <= x <= width - 160 and y + 100 < height):
            continue
        if all(rgb[i:i+48] == color * 16
               for dy, left, right in ((0, tl, tr), (100, bl, br))
               for dx, color in ((-80, left), (80, right))
               for i in [((y + dy) * width + x + dx) * 3]):
            return True


def scenario(proc, work, terminal, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    desktop.qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    ppm = work / "wayland.ppm"
    deadline = time.monotonic() + timeout
    output = ""
    while time.monotonic() < deadline and proc.poll() is None:
        output = serial.read_text(errors="replace")
        if "wlshmtest: FAIL" in output or "EWWAYD_CLIENT_FAIL" in output:
            break
        if all(marker in output for marker in MARKERS):
            desktop.qmp(proc, "screendump", filename=str(ppm), format="ppm")
            if pattern(ppm.read_bytes()):
                desktop.qmp(proc, "screendump", filename=str(work / "wayland.png"), format="png")
                print("PASS", *MARKERS, "XWin quadrant pixels")
                return
        time.sleep(0.25)
    if proc.poll() is None:
        desktop.qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
    print(output[-4000:])
    missing = [marker for marker in MARKERS if marker not in output]
    raise RuntimeError(f"Missing markers {missing}" if missing else "Missing Wayland quadrants")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "rootfs")
        prepare(args.root)
        desktop.run(args, work, scenario)
