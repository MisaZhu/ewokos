"""Boot the staged AArch64 tjs in a disposable virt image with no host network access."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent
BASIC = PORT / "system/etc/basic"


def fixture(work, root, workers, process, loopback):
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
    commands = ["--version", "run hello.js", "run /home/root/hello.js", "run ./meta.js"]
    expected = ["hello from tjs on EwokOS", "cwd: /home/root", "timer fired",
                "read back: stage-1 upstream ok"] * 2
    expected.append("module url: file:///home/root/meta.js")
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
    if loopback:
        files += ["drivers/virt/net", "drivers/netd", "home/root/net-tcp.js"]
        commands.append("run /home/root/net-tcp.js")
        expected += ["listen port:", "client: 127.0.0.1", "-> 127.0.0.1",
                     "server got: ping", "tjs net ok"]
    for name in files:
        dest = tree / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, dest)
    (tree / "home/root/meta.js").write_text("console.log('module url:', import.meta.url);\n")
    init = tree / "etc/init.rd"
    script = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if script.count(session) != 1:
        raise RuntimeError("expected one basic console session")
    # Run the same shell commands as on hardware, from a non-root cwd.
    # A script also avoids the 256-byte limit on a single init command.
    batch = "cd /home/root\n" + "".join(f"/bin/tjs {cmd}\n" for cmd in commands)
    (tree / "etc/tjs-test").write_text(batch)
    line = '@/bin/session -t /dev/tty0 "/bin/shell /etc/tjs-test"'
    if loopback:
        line = ("@/bin/ipcserv /drivers/virt/net /dev/eth0\n"
                "@/bin/ipcserv /drivers/netd /dev/net0 /dev/eth0 192.0.2.2 255.255.255.0 192.0.2.1\n"
                + line)
    init.write_text(script.replace(session, line))
    image = work / "txiki.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, image, "64M"], check=True)
    return image, expected


def run(work, kernel, image, timeout, loopback):
    log = work / "console.log"
    command = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
               "-cpu", "max", "-m", "1024", "-smp", "4", "-display", "none",
               "-serial", "stdio", "-kernel", kernel,
               "-drive", f"file={image},format=raw,id=blk0,if=none",
               "-device", "virtio-blk-device,drive=blk0"]
    if loopback:
        # A single-endpoint hub has no connection to the host or outside network.
        command += ["-netdev", "hubport,id=local,hubid=7",
                    "-device", "virtio-net-device,netdev=local"]
    else:
        command += ["-nic", "none"]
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
    parser.add_argument("--loopback", action="store_true", help="test TCP via isolated netd")
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="ewok-txiki-") as name:
        work = Path(name)
        image, expected = fixture(work, args.root, args.workers, args.process, args.loopback)
        output = run(work, args.kernel, image, args.timeout, args.loopback)
        print(output)
        # A script can print every success marker and still emit a late exception.
        # The process test deliberately prints "spawn error:" for a missing binary.
        failure = re.search(r"^\s*(?:[A-Za-z]*Error:|Uncaught\b|Unhandled\b).*|realpath failure",
                            output, re.M)
        if failure:
            raise RuntimeError("guest JavaScript failure: " + failure[0].strip())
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
