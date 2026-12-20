"""Boot an isolated X image and check the Native Shell window and IPC audit.

Build first with make -C porting.qemu/kernel QEMU_MEM=1024 and
make -C porting.qemu/system x NSH=yes. Requires mke2fs and qemu-system-aarch64.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent


def image(work, sync):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    if not (root / "apps/nsh/nsh").is_file():
        raise RuntimeError("Rebuild the X image with NSH=yes")
    if sync:
        settings = root / "etc/x/x.json"
        config = json.loads(settings.read_text())
        config["fps_async"] = 0
        settings.write_text(json.dumps(config))
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/drivers/xserverd" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    # Run on the serial console after X has launched. Invoke session
    # directly, because bgrun joins argv and discards the inner quotes.
    init.write_text(profile.replace(session, "") +
                    '\n@/bin/sleep 4\n@/bin/session -t /dev/tty0 '
                    '"/apps/nsh/nsh --smoke" /bin/ipcstat\n')
    disk = work / "nsh.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def run(work, memory, timeout, sync):
    disk = image(work, sync)
    log = work / "serial.log"
    command = [
        "qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
        "-cpu", "max", "-m", str(memory), "-smp", "4", "-display", "none",
        "-serial", f"file:{log}", "-monitor", "none", "-device", "ramfb",
        "-kernel", PORT / "kernel/kernel8.img",
        "-drive", f"file={disk},format=raw,id=blk0,if=none",
        "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
        "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
        "-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd",
    ]
    with subprocess.Popen(command) as proc:
        try:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline and proc.poll() is None:
                if log.exists() and b"login:" in log.read_bytes():
                    break
                time.sleep(0.2)
        finally:
            proc.terminate()
    output = log.read_text(errors="replace") if log.exists() else ""
    print(output)
    expected = "present=keyed" if sync else "present=async"
    markers = ("IPC_IO_FRAME=1", expected, "NSH_SMOKE_OK", "audit_errors=0", "login:")
    if (not all(s in output for s in markers)
            or any(s in output for s in ("NSH_SMOKE_FAIL", "abort!!"))):
        raise SystemExit("Native Shell guest test failed or timed out")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024, help="kernel QEMU_MEM in MiB")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--sync", action="store_true",
                        help="disable fps_async in the temporary image and check keyed presentation")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), args.memory, args.timeout, args.sync)
