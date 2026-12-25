"""Test yt-dlp in the guest through an isolated QEMU synthetic HTTP responder."""
import argparse
from pathlib import Path
import shlex
import shutil
import subprocess
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parent
PAYLOAD = b"synthetic-downloaded-content\n"
ORIGINAL = "untouched-original-file"


def respond():
    stream = sys.stdin.buffer
    if stream.readline(1024).split() != [b"GET", b"/sample.mp4", b"HTTP/1.1"]:
        return 1
    for _ in range(64):
        if stream.readline(2048) == b"\r\n":
            sys.stdout.buffer.write(b"HTTP/1.1 200 OK\r\nContent-Type: video/mp4\r\n"
                                    b"Connection: close\r\nContent-Length: %d\r\n\r\n" %
                                    len(PAYLOAD) + PAYLOAD)
            return 0
    return 1


def fixture(work, root):
    tree = work / "tree"
    shutil.copytree(PORT / "system/etc/basic", tree / "etc")
    for path in (
        "etc/passwd etc/group etc/crontab etc/sudoers drivers/virt/ttyd drivers/logd "
        "drivers/piped drivers/timerd drivers/ramfsd drivers/nulld drivers/virt/net drivers/netd "
        "bin/yt-dlp bin/cat bin/bgrun bin/session bin/ipcserv bin/login bin/shell bin/echo "
        "sbin/sessiond sbin/init sbin/core sbin/boot sbin/vfsd sbin/switchroot sbin/sudod "
        "sbin/sdfsd sbin/cron"
    ).split():
        dest = tree / path
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / path, dest)
    home = tree / "home/root"
    home.mkdir(parents=True)
    home.chmod(0o777)
    (home / "sample.mp4").write_text(ORIGINAL + "\n")
    init = tree / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if init.read_text().count(session) != 1:
        raise RuntimeError("missing console session")
    init.write_text(init.read_text().replace(session,
        "@/bin/ipcserv /drivers/virt/net /dev/eth0\n"
        "@/bin/ipcserv /drivers/netd /dev/net0 /dev/eth0 10.0.2.15 255.255.255.0 10.0.2.2\n"
        '@/bin/session -t /dev/tty0 "/bin/shell /etc/download-test"'))
    (tree / "etc/download-test").write_text(
        "cd /home/root\n/bin/yt-dlp http://10.0.2.100/sample.mp4\n"
        "/bin/cat sample.mp4\n/bin/cat sample-1.mp4\n/bin/echo DOWNLOAD_DONE\n")
    image = work / "guest.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, image, "64M"], check=True)
    return image


def run(args, work):
    image = fixture(work, args.root)
    responder = shlex.join([sys.executable, "-B", str(Path(__file__).resolve()), "--respond"])
    nic = "user,id=video,restrict=on,guestfwd=tcp:10.0.2.100:80-cmd:" + responder.replace(",", ",,")
    command = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
               "-cpu", "max", "-m", "1024", "-smp", "4", "-display", "none",
               "-serial", "stdio", "-kernel", args.kernel,
               "-drive", f"file={image},format=raw,id=blk0,if=none",
               "-device", "virtio-blk-device,drive=blk0",
               "-netdev", nic, "-device", "virtio-net-device,netdev=video"]
    log = work / "console.log"
    with log.open("w") as stream, subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT) as proc:
        try:
            deadline = time.monotonic() + args.timeout
            while proc.poll() is None and time.monotonic() < deadline:
                if "DOWNLOAD_DONE" in log.read_text(errors="replace"):
                    break
                time.sleep(.1)
        finally:
            proc.terminate()
            try:
                proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    output = log.read_text(errors="replace")
    print(output)
    pos = 0
    for marker in ("Saving sample-1.mp4", f"Downloaded {len(PAYLOAD)} bytes", ORIGINAL,
                   PAYLOAD.decode().strip(), "DOWNLOAD_DONE"):
        pos = output.index(marker, pos) + len(marker)
    print("PASS isolated guest HTTP download, content and no overwrite")


if __name__ == "__main__":
    if sys.argv[1:] == ["--respond"]:
        sys.exit(respond())
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--timeout", type=int, default=60)
    with tempfile.TemporaryDirectory(prefix="ew-download-") as tmp:
        run(parser.parse_args(), Path(tmp))
