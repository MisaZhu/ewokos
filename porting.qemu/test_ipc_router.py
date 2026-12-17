"""Run IPC guest tests on an isolated copy of a built AArch64 basic rootfs."""
import argparse
import json
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

PORT = Path(__file__).resolve().parent
SOCKET = PORT.parent / "system/network/libs/socket"


def image(work, cores, bench_runs=0):
    tree = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", tree, symlinks=True)
    shutil.copy2(SOCKET / "aarch64/unixsocktest", tree / "bin/unixsocktest")
    (tree / "bin/unixsocktest").chmod(0o755)
    shutil.copy2(SOCKET / "aarch64/servicecheck", tree / "bin/servicecheck")
    (tree / "bin/servicecheck").chmod(0o755)
    # Only the disposable image grants the capability fixture permission
    # to mint test objects. The emulator is launched without networking.
    policy = tree / "etc/cap.json"
    config = json.loads(policy.read_text())
    config["rules"].append({"cmd": "/bin/movetest",
                            "caps": [{"type": "root", "rights": "rwxg"}]})
    # Only the temporary benchmark needs SYS_PROC_PRIORITY to model inversion.
    config["rules"].append({"cmd": "/bin/fastbench",
                            "caps": [{"type": "root", "rights": "rwxg"}]})
    policy.write_text(json.dumps(config))
    scratch = tree / "route-scratch"
    scratch.mkdir()
    scratch.chmod(0o777)
    init = tree / "etc/init.rd"
    session = "/bin/session -r -t /dev/tty0"
    tests = "servicecheck fastbench unixsocktest posixtest ipcstress routecheck ipcbench ipcstat msgtest buftest lendtest movetest".split()
    if bench_runs:
        tests = ["fastbench"] * bench_runs + ["ipcstat"]
    script = init.read_text().replace("@/bin/bgrun /bin/session",
        "@/bin/ipcserv /bin/servicecheck serve\n@/bin/bgrun /bin/session")
    if script.count(session) != 1:
        raise RuntimeError("Expected one console session in init.rd")
    init.write_text(script.replace(session, session + "".join(" /bin/" + t for t in tests)))
    cfg = tree / "etc/kernel/kernel.conf"
    cfg.write_text(cfg.read_text().replace("cores = 0", "cores = " + str(cores)))
    img = work / "ipc.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, img, "64M"], check=True)
    return img


def run(work, page, cores, bench_runs=0):
    img = image(work, cores, bench_runs)
    log = work / "console.log"
    # virt's interrupt controller expects four CPUs even with one guest core.
    command = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
               "-cpu", "cortex-a72" if page == "64k" else "max", "-m", "1024",
               "-smp", "4", "-serial", "stdio", "-display", "none", "-nic", "none",
               "-kernel", PORT / "kernel/kernel8.img", "-drive",
               f"file={img},format=raw,id=blk0,if=none", "-device", "virtio-blk-device,drive=blk0"]
    with log.open("w") as stream:
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stream,
                                stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline:
                text = log.read_text(errors="replace")
                if any(x in text for x in ("login:", "abort!!", "FAIL")) or proc.poll() is not None:
                    break
                time.sleep(0.3)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    print(text, flush=True)
    expected = ["fastbench: scheduling PASS", "fastbench: PASS", "servicecheck: PASS", "ipcstress: frames PASS", "ipcstress: selective PASS", "ipcstress: MPMC PASS", "ipcstress: PASS",
                "ipcperf: bytes=8192 n=100", "audit_errors=0",
                "unixsocktest: resize PASS", "unixsocktest: ring PASS",
                "unixsocktest: PASS", "posixtest: adaptive",
                "posixtest: native tickets PASS", "posixtest: PASS",
                "routecheck: modes PASS", "routecheck: writes PASS", "routecheck: PASS", "ipcbench: PASS",
                "ipcstat: packets since boot", "msgtest: PASS", "lendtest: PASS",
                "movetest: PASS", "buftest: byte quota PASS", "login:",
                f"buftest: PASS ({int(page[:-1])*1024}-byte pages)"]
    expected.append("fastbench: adaptive PASS")
    if cores > 1:
        expected.append("fastbench: batch PASS")
    if bench_runs:
        expected = ["ipcstat: core=0 stage=match", "login:"]
        if text.splitlines().count("fastbench: PASS") != bench_runs:
            raise RuntimeError(f"incomplete fastbench series ({page}, {cores} cores)")
    core_line = "kernel: start cores ... " + " ".join(map(str, range(cores)))
    if (core_line not in text.splitlines() or "FAIL" in text or "abort!!" in text
            or not all(key in text for key in expected)):
        raise RuntimeError(f"IPC regression failed ({page}, {cores} cores)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--matrix", action="store_true", help="rebuild kernels for 4/16/64 KiB pages")
    parser.add_argument("--bench-runs", type=int, choices=range(1, 9),
                        help="run only repeated fastbench and ipcstat in each guest")
    args = parser.parse_args()
    subprocess.run(["make", "-C", SOCKET, "ARCH=aarch64", "HW=virt",
                    "aarch64/unixsocktest", "aarch64/servicecheck"], check=True)
    configs = [("4k", 4), ("64k", 4), ("16k", 1), ("16k", 4)] if args.matrix else [("16k", 4)]
    previous = None
    for page, cores in configs:
        print(f"Testing {page} with {cores} cores", flush=True)
        if args.matrix and previous != page:
            subprocess.run(["make", "-B", "-j6", "-C", PORT / "kernel", "QEMU_MEM=1024",
                            "PAGE_SIZE=" + page], check=True, stdout=subprocess.DEVNULL)
            previous = page
        with tempfile.TemporaryDirectory(prefix="ewok-ipc-") as name:
            run(Path(name), page, cores, args.bench_runs)


if __name__ == "__main__":
    main()
