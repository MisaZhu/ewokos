"""Boot the staged AArch64 tjs in a disposable virt image without networking."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent
BASIC = PORT / "system/etc/basic"


def fixture(work, root, workers, process):
    # Select the console-only dependencies so a full desktop build works too.
    # Do not copy user home directories, network settings or private keys.
    tree = work / "rootfs"
    shutil.copytree(BASIC, tree / "etc")
    files = [
        "etc/passwd", "etc/group", "etc/crontab", "etc/sudoers",
        "drivers/virt/ttyd", "drivers/logd", "drivers/piped", "drivers/timerd",
        "drivers/ramfsd", "drivers/nulld", "bin/tjs", "bin/bgrun", "bin/session",
        "bin/ipcserv", "bin/login", "bin/shell", "bin/echo",
        "sbin/sessiond", "sbin/init", "sbin/core", "sbin/boot", "sbin/vfsd",
        "sbin/switchroot", "sbin/sudod", "sbin/sdfsd", "sbin/cron",
        "home/root/hello.js",
    ]
    commands = ["--version", "run /home/root/hello.js"]
    expected = ["hello from tjs on EwokOS", "timer fired", "read back: stage-1 upstream ok"]
    if workers:
        files += ["home/root/worker-" + name + ".js"
                  for name in ("main", "child", "sab", "sab-child")]
        commands += ["run /home/root/worker-main.js", "run /home/root/worker-sab.js"]
        expected += ["worker large payload: 131072", "channel reply: pong:ping",
                     "worker ok", "worker sab ok"]
    if process:
        files.append("home/root/process.js")
        commands.append("run /home/root/process.js")
        expected += ["spawn stdout:", "hello-spawn", "spawn error:", "process ok"]
    for name in files:
        dest = tree / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, dest)
    init = tree / "etc/init.rd"
    script = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if script.count(session) != 1:
        raise RuntimeError("expected one basic console session")
    # bgrun would strip the quotation marks that separate the session commands.
    line = "@/bin/session -t /dev/tty0" + "".join(f' "/bin/tjs {cmd}"' for cmd in commands)
    if len(line.encode()) >= 256:
        raise RuntimeError("session command would be truncated")
    init.write_text(script.replace(session, line))
    image = work / "txiki.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, image, "64M"], check=True)
    return image, expected


def run(work, kernel, image, timeout):
    log = work / "console.log"
    command = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
               "-cpu", "max", "-m", "1024", "-smp", "4", "-display", "none",
               "-serial", "stdio", "-nic", "none", "-kernel", kernel,
               "-drive", f"file={image},format=raw,id=blk0,if=none",
               "-device", "virtio-blk-device,drive=blk0"]
    with log.open("w") as stream, subprocess.Popen(
            command, stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT) as proc:
        try:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                output = log.read_text(errors="replace")
                if "login:" in output:
                    return output
                if proc.poll() is not None:
                    break
                time.sleep(0.1)
            raise RuntimeError("guest did not reach login\n" + log.read_text(errors="replace"))
        finally:
            proc.terminate()
            try:
                proc.wait(5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--workers", action="store_true", help="test workers and SharedArrayBuffer")
    parser.add_argument("--process", action="store_true", help="test child output and failed spawn")
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ewok-txiki-") as name:
        work = Path(name)
        image, expected = fixture(work, args.root, args.workers, args.process)
        output = run(work, args.kernel, image, args.timeout)
        print(output)
        version = re.search(r"^v(\d+\.\d+\.\d+[^\s]*)\s*$", output, re.M)
        if not version or "version: " + version[1] not in output:
            raise RuntimeError("missing or inconsistent tjs version")
        pos = version.end()
        for marker in expected:
            found = output.find(marker, pos)
            if found == -1:
                raise RuntimeError("missing tjs result: " + marker)
            pos = found + len(marker)
        print("txiki.js smoke test PASS")


if __name__ == "__main__":
    main()
