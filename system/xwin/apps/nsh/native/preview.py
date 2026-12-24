"""Preview an nsh native TSX source in a temporary AArch64 QEMU guest."""

import argparse
from contextlib import contextmanager
from pathlib import Path
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[4]
PORT = ROOT / "porting.qemu"


def image(work):
    tree = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", tree)
    binary = ROOT / "system/build_aarch64/virt/rootfs/apps/nsh-native/nsh-native"
    shutil.copy2(binary, tree / "bin/nsh-native")
    init = tree / "etc/init.rd"
    lines = init.read_text().splitlines()
    share = "#@/bin/ipcserv /drivers/virt/virtfsd"
    sessions = [line for line in lines if line.startswith("@/bin/bgrun /bin/session -r")]
    if len(sessions) != 1 or lines.count(share) != 1:
        raise RuntimeError("Expected the virt startup profile with a disabled share")
    lines.remove(sessions[0])
    lines[lines.index(share)] = share[1:]
    lines.extend(["@/bin/sleep 4",
                  '@/bin/session -t /dev/tty0 "/bin/nsh-native /mnt/share/live.ui" /bin/ipcstat'])
    init.write_text("\n".join(lines) + "\n")
    disk = work / "preview.img"
    mkfs = shutil.which("mke2fs") or "/opt/homebrew/opt/e2fsprogs/sbin/mke2fs"
    subprocess.run([mkfs, "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, disk, "512M"], check=True, stdout=sys.stderr)
    return disk


@contextmanager
def child(command, **kwargs):
    with subprocess.Popen(command, **kwargs) as proc:
        try:
            yield proc
        finally:
            if proc.poll() is None:
                proc.terminate()
                try:
                    proc.wait(timeout=3)
                except subprocess.TimeoutExpired:
                    proc.kill()


def preview(work, args):
    share = work / "share"
    share.mkdir()
    live = share / "live.ui"
    watch = ["node", HERE / "compile.js", args.source, work / "ui.h", "--watch", "--shared", live]
    with child(watch, stdin=subprocess.DEVNULL, stdout=sys.stderr) as compiler:
        deadline = time.monotonic() + 15
        while not live.is_file():
            if compiler.poll() is not None or time.monotonic() >= deadline:
                raise RuntimeError("No initial UI from compiler, check TSX diagnostics")
            time.sleep(.1)
        disk = image(work)
        print(f"Preview serial log: {work / 'serial.log'}", file=sys.stderr)
        qemu = [
            "qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
            "-cpu", "max", "-m", "1024", "-smp", "4", "-serial", f"file:{work}/serial.log",
            "-device", "ramfb", "-kernel", PORT / "kernel/kernel8.img",
            "-drive", f"file={disk},format=raw,id=blk0,if=none",
            "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
            "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
            "-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd",
            "-fsdev", f"local,id=fsdev0,path={share},security_model=none,readonly=on",
            "-device", "virtio-9p-device,fsdev=fsdev0,mount_tag=hostshare",
        ]
        if args.headless:
            qemu.extend(["-display", "none", "-qmp", "stdio"])
        with child(qemu) as guest:
            while guest.poll() is None:
                if compiler.poll() is not None:
                    raise RuntimeError("TSX watcher exited unexpectedly")
                time.sleep(.2)
            return guest.returncode


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("source", type=Path, nargs="?", default=HERE / "Counter.tsx")
    parser.add_argument("--headless", action="store_true", help="use QMP on stdin/stdout")
    options = parser.parse_args()
    signal.signal(signal.SIGTERM, signal.default_int_handler)
    try:
        with tempfile.TemporaryDirectory(prefix="nsh-preview-") as temp:
            sys.exit(preview(Path(temp), options))
    except KeyboardInterrupt:
        sys.exit(130)
