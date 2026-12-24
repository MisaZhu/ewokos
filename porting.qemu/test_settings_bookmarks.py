"""Verify native Wi-Fi bookmark migration in a disposable virt desktop."""
from types import SimpleNamespace
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, machine


def image(work):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    system = PORT.parent / "system"
    settings = system / "xwin/apps/settings"
    src = work / "probe"
    src.mkdir()
    shutil.copy2(settings / "Makefile", src)
    shutil.copy2(settings / "Bookmarks.h", src)
    shutil.copy2(settings / "SettingsJson.h", src)
    shutil.copy2(PORT / "settings_bookmarks.cc", src)
    subprocess.run(["make", "-C", src, "ARCH=aarch64", "HW=virt",
                    f"SYS_DIR={system}", f"APP_DIR={root}/bin",
                    "BSP_LFLAGS=-lbsp -larch_virt", f"{root}/bin/settings"], check=True)

    init = root / "etc/init.rd"
    init.write_text(init.read_text().replace("@/bin/bgrun /bin/session -r -t /dev/tty0", ""))
    with (root / "etc/x/xinit.rd").open("a") as xinit:
        xinit.write("\n@/bin/settings &\n")
    home = root / "home/misa"
    (home / ".nsh").mkdir(parents=True, exist_ok=True)
    (home / ".bookmark-fixture").touch()
    for slot in (0, 1):
        (home / f".settings-wifi-{slot}").unlink(missing_ok=True)
    # NSH hashes the full TSX entry path with FNV-1a and alternates slots.
    key = 14695981039346656037
    for byte in b"/apps/settings/res/App.tsx":
        key = ((key ^ byte) * 1099511628211) & ((1 << 64) - 1)
    for slot, names in enumerate([["Studio 5G", "咖啡厅", 'a"b\\c'], ["expired"]]):
        encoded = json.dumps(names, ensure_ascii=False, separators=(",", ":"))
        entry = [4-slot, [["settings.knownNetworks", encoded]]]
        (home / ".nsh" / f"{key:016x}-{slot}").write_text(
            json.dumps(entry, ensure_ascii=False, separators=(",", ":")))

    disk = work / "bookmarks.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    subprocess.run(["debugfs", "-w", "-R", "set_inode_field /home/misa uid 100", disk], check=True)
    return disk


def run(work):
    log = work / "serial.log"
    log.touch()
    cmd = machine(image(work), log, SimpleNamespace(memory=1024))
    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            deadline = time.monotonic()+90
            while proc.poll() is None and time.monotonic() < deadline:
                data = log.read_text(errors="replace")
                if "BOOKMARK_PASS" in data:
                    print("BOOKMARK_PASS")
                    return
                if "BOOKMARK_FAIL" in data or "abort!!" in data:
                    break
                time.sleep(.25)
            raise RuntimeError(log.read_text(errors="replace")[-1000:])
        finally:
            proc.terminate()


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp))
