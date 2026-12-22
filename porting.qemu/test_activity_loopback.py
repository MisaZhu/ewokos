"""Test netd byte counters in an isolated virt guest with two TCP peers."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, machine, wait_for


def run(work, args):
    source = args.port
    root = work / "rootfs"
    shutil.copytree(source / "system/build_aarch64", root)
    build = source.parent / "system/build_aarch64/virt"
    obj = work / "peer.o"
    subprocess.run(["aarch64-none-elf-gcc", "-O2", "-Wall", "-Werror", "-c",
                    "-I"+str(build / "include"), PORT / "activity_loopback.c", "-o", obj], check=True)
    subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-o", root / "bin/peer",
                    "-L"+str(build / "lib"), "-lsocket", "--start-group", "-lewoksys",
                    "-lc", "-lgloss", "-lopenlibm", "--end-group"], check=True)
    init = root / "etc/init.rd"
    net = "@/bin/ipcserv /drivers/netd /dev/net0 /dev/eth0"
    startup, sep, _ = init.read_text().partition(net)
    if not sep:
        raise RuntimeError("Expected virt netd startup")
    startup = startup.replace("@/bin/bgrun /bin/session -r -t /dev/tty0", "")
    init.write_text(startup + net + " 192.0.2.2 255.255.255.0 192.0.2.1\n"
                    "@/bin/bgrun /bin/peer server\n@/bin/sleep 1\n@/bin/peer client\n")
    disk = work / "activity.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    log = work / "serial.log"
    cmd = machine(disk, log, args)
    cmd[cmd.index("-kernel")+1] = source / "kernel/kernel8.img"
    # One guest on a hub without host networking or forwarding.
    cmd += ["-netdev", "hubport,id=local,hubid=7", "-device", "virtio-net-device,netdev=local"]
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            end = time.monotonic() + 40
            for role in ("SERVER", "CLIENT"):
                wait_for(proc, log, "ACTIVITY_PASS_"+role, end)
        finally:
            proc.terminate()
            output = log.read_text(errors="replace")
            print(output[-1000:])
    if "ACTIVITY_FAIL" in output:
        raise RuntimeError("Guest counters failed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT)
    parser.add_argument("--memory", type=int, default=1024)
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), parser.parse_args())
