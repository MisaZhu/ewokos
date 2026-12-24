"""Run IPC guest tests on an isolated copy of a built AArch64 basic rootfs."""
import argparse
import json
import re
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

PORT = Path(__file__).resolve().parent
SOCKET = PORT.parent / "system/network/libs/socket"
CONTRACTS = {"corecontract": "c", "msgcontract": "m", "memcontract": "b"}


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
    if not bench_runs:
        (tree / "etc/regiontest-quarantine").touch()
        # Exercise DMA pinning, then revoke this slot and check denial.
        config["rules"].append({"cmd": "/bin/regiontest",
                                "caps": [{"type": "dma", "block": 0, "rights": "w"}]})
    policy.write_text(json.dumps(config))
    scratch = tree / "route-scratch"
    scratch.mkdir()
    scratch.chmod(0o777)
    init = tree / "etc/init.rd"
    session = "/bin/session -r -t /dev/tty0"
    tests = "servicecheck fastbench unixsocktest posixtest ipcstress routecheck ipcbench msgtest buftest lendtest movetest regiontest".split()
    if bench_runs:
        tests = ["fastbench"] * bench_runs + ["ipcstat"]
    paths = ["/bin/" + t for t in tests]
    if not bench_runs:
        # Only in this disposable tree. Leave cap-sensitive command paths intact.
        for test, alias in CONTRACTS.items():
            shutil.copy2(tree / "bin" / test, tree / alias)
            paths.append("/" + alias)
        paths.append("/bin/ipcstat")
    args = "".join(" " + path for path in paths)
    if len(("@/bin/bgrun " + session + args).encode()) >= 256:  # PROC_INFO_MAX_CMD_LEN
        raise RuntimeError("IPC guest command would be truncated")
    script = init.read_text().replace("@/bin/bgrun /bin/session",
        "@/bin/ipcserv /bin/servicecheck serve\n@/bin/bgrun /bin/session")
    if script.count(session) != 1:
        raise RuntimeError("Expected one console session in init.rd")
    init.write_text(script.replace(session, session + args))
    cfg = tree / "etc/kernel/kernel.conf"
    cfg.write_text(cfg.read_text().replace("cores = 0", "cores = " + str(cores)))
    img = work / "ipc.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", tree, img, "64M"], check=True)
    return img


def host_snapshot(pid):
    """Linux cgroup totals and QEMU vCPU runnable delays, in microseconds."""
    result = {"wall": time.monotonic_ns() // 1000}
    try:
        stats = Path("/sys/fs/cgroup/cpu.stat").read_text()
        for key, val in (line.split() for line in stats.splitlines()):
            if key in ("nr_throttled", "throttled_usec"):
                result[key] = int(val)
    except OSError:
        pass
    for task in Path(f"/proc/{pid}/task").glob("*"):
        try:
            match = re.fullmatch(r"CPU (\d+)/(?:TCG|KVM)", task.joinpath("comm").read_text().strip())
            if match:
                run, wait, _ = map(int, task.joinpath("schedstat").read_text().split())
                result[f"cpu{match[1]}_run"] = run // 1000
                result[f"cpu{match[1]}_wait"] = wait // 1000
        except (OSError, ValueError):
            continue
    return result


def host_windows(log, pid, state):
    """Only compare distinct observations. Never invent zero-width samples."""
    offset = log.rfind("\n") + 1
    lines = log[state["offset"]:offset].splitlines()
    state["offset"] = offset
    marks = [m[1] for line in lines
             if (m := re.match(r"fastbench: (serving core=[01]|(?:same|cross) (?:queued|auto))", line))]
    if not marks:
        return
    end = host_snapshot(pid)
    for mark in marks:
        if mark.startswith("serving"):
            if mark.endswith("0"):
                state["run"] += 1
        else:
            begin = state.get("start")
            label = f"host: run={state['run']} {mark}"
            if len(marks) == 1 and begin and end["wall"] > begin["wall"]:
                values = " ".join(f"{k}={v-begin[k]}" for k, v in end.items() if k in begin)
                state["rows"].append(f"{label} {values}")
            else:
                state["rows"].append(f"{label} unresolved")
        state["start"] = end


def check_counters(text, cores, matrix):
    audits = re.findall(r"\baudit_errors=(\S+)", text)
    if (matrix and not audits) or any(value != "0" for value in audits):
        raise RuntimeError(f"missing or failed IPC audit: {audits}")
    if not matrix:
        return  # Saved comparison kernels can predate the shard counters.
    rows = re.findall(r"^ipcstat: core=(\d+) shard_calls=(\d+) shard_replies=(\d+) fallback=\d+$",
                      text, re.MULTILINE)
    if len(rows) != cores or {int(row[0]) for row in rows} != set(range(cores)):
        raise RuntimeError("missing or duplicate per-core IPC shard counters")
    # Idle cores need not participate. Both directions must hit somewhere.
    if not all(any(int(row[i]) for row in rows) for i in (1, 2)):
        raise RuntimeError("no IPC shard calls or replies")


def run(work, page, cores, bench_runs=0, host_stats=False, kernel=None, matrix=False):
    host = {"run": 0, "offset": 0, "rows": []}
    img = image(work, cores, bench_runs)
    log = work / "console.log"
    # virt's interrupt controller expects four CPUs even with one guest core.
    command = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
               "-cpu", "cortex-a72" if page == "64k" else "max", "-m", "1024",
               "-smp", "4", "-serial", "stdio", "-display", "none", "-nic", "none",
               "-kernel", kernel or PORT / "kernel/kernel8.img", "-drive",
               f"file={img},format=raw,id=blk0,if=none", "-device", "virtio-blk-device,drive=blk0"]
    if host_stats:
        command.extend(["-name", "ewok,debug-threads=on"])
    with log.open("w") as stream:
        proc = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stream,
                                stderr=subprocess.STDOUT)
        try:
            deadline = time.monotonic() + 180
            while time.monotonic() < deadline:
                text = log.read_text(errors="replace")
                if host_stats and "fastbench:" in text:
                    host_windows(text, proc.pid, host)
                if any(x in text for x in ("login:", "abort!!", "FAIL")) or proc.poll() is not None:
                    break
                time.sleep(0.01 if host_stats else 0.3)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()
    print(text, flush=True)
    if host_stats:
        print("host: wall, cpuN_run, cpuN_wait and throttled_usec in us")
        print(*host["rows"], sep="\n", flush=True)
    expected = ["fastbench: scheduling PASS", "fastbench: PASS", "servicecheck: PASS", "ipcstress: frames PASS", "ipcstress: selective PASS", "ipcstress: MPMC PASS", "ipcstress: PASS",
                "ipcperf: bytes=8192 n=100", "audit_errors=0",
                "unixsocktest: resize PASS", "unixsocktest: ring PASS",
                "unixsocktest: PASS", "posixtest: adaptive",
                "posixtest: native tickets PASS", "posixtest: PASS",
                "routecheck: modes PASS", "routecheck: writes PASS", "routecheck: PASS", "ipcbench: PASS",
                "ipcstat: packets since boot", "msgtest: PASS", "lendtest: PASS",
                "movetest: PASS", "buftest: byte quota PASS", "login:",
                f"buftest: PASS ({int(page[:-1])*1024}-byte pages)"]
    expected.append("virtio-blk: DMA pin transfer PASS")
    expected.extend(["regiontest: range PASS", "regiontest: lifecycle PASS", "regiontest: DMA quarantine PASS", "regiontest: DMA PASS", "regiontest: PASS"])
    expected.extend(["msgtest: rpc endpoints=1 ", "msgtest: rpc endpoints=2 ",
                     "msgtest: close cancel exit PASS", "fastbench: adaptive PASS"])
    if not bench_runs:
        lines = text.splitlines()
        markers = [name + ": PASS" for name in CONTRACTS]
        markers.extend(["msgcontract: caller verified", "msgcontract: queue generations verified",
                        "memcontract: owner verified", "corecontract: process quota and wake PASS"])
        for marker in markers:
            if lines.count(marker) != 1:
                raise RuntimeError(f"expected exactly one {marker} ({page}, {cores} cores)")
        if matrix:
            audit = [line for line in lines if line.startswith("ipcstat: objects=")]
            if len(audit) != 1 or not re.fullmatch(
                    r"ipcstat: objects=0 handles=0 queued=0 live=0 uid=0 peak=\d+ denied=\d+ audit_errors=0",
                    audit[0]):
                raise RuntimeError(f"unclean final IPC audit ({page}, {cores} cores): {audit}")
        required = {"servicecheck: socket, stream, block regions PASS",
                    "routecheck: region reuse and trim PASS",
                    "routecheck: AUTO cold reuse trim PASS",
                    "ipcbench: registrations=1 submitted=32 hits=31 failures=0"}
        checked = re.findall(r"^ipcbench-(auto|legacy|packet|region): first_ns=\d+ "
                             r"warm_n=31 warm_median_ns=\d+ verified=32$", text, re.MULTILINE)
        if sorted(checked) != ["auto", "legacy", "packet", "region"]:
            raise RuntimeError(f"incomplete 32 KiB data checks ({page}, {cores} cores): {checked}")
        windows = re.findall(r"^ipcbench-window: mode=(auto|legacy|packet|region) last_n=15 "
                             r"median_ns=\d+ mean32_ns=\d+$", text, re.MULTILINE)
        if sorted(windows) != sorted(checked):
            raise RuntimeError(f"incomplete 32 KiB windows ({page}, {cores} cores): {windows}")
        auto = re.findall(r"^ipcbench-auto-region: registrations=1 submitted=(\d+) "
                          r"hits=(\d+) failures=0$", text, re.MULTILINE)
        if len(auto) != 1:
            raise RuntimeError(f"invalid AUTO Region counters ({page}, {cores} cores): {auto}")
        submitted, hits = map(int, auto[0])
        if not 11 <= submitted <= 31 or hits != submitted-1:
            raise RuntimeError(f"invalid AUTO reuse ({page}, {cores} cores): {auto}")
        missing = required.difference(text.splitlines())
        if missing:
            raise RuntimeError(f"missing Region checks ({page}, {cores} cores): {sorted(missing)}")
    if cores > 1:
        expected.append("fastbench: batch PASS")
    if "FAIL" in text or "abort!!" in text:
        raise RuntimeError(f"guest failure ({page}, {cores} cores), see console above")
    check_counters(text, cores, matrix)
    if bench_runs:
        expected = ["ipcstat: core=0 stage=match", "login:"]
        if text.splitlines().count("fastbench: PASS") != bench_runs:
            raise RuntimeError(f"incomplete fastbench series ({page}, {cores} cores)")
    core_line = "kernel: start cores ... " + " ".join(map(str, range(cores)))
    if (core_line not in text.splitlines()
            or not all(key in text for key in expected)):
        raise RuntimeError(f"IPC regression failed ({page}, {cores} cores)")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    build = parser.add_mutually_exclusive_group()
    build.add_argument("--kernel", type=Path,
                       help="boot a saved 16 KiB AArch64 image for a four-core comparison")
    build.add_argument("--matrix", action="store_true", help="rebuild kernels for 4/16/64 KiB pages")
    parser.add_argument("--bench-runs", type=int, choices=range(1, 9),
                        help="run only repeated fastbench and ipcstat in each guest")
    parser.add_argument("--host-stats", action="store_true",
                        help="sample Linux vCPU run/wait and cgroup throttling at benchmark boundaries")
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
            run(Path(name), page, cores, args.bench_runs, args.host_stats, args.kernel, matrix=args.matrix)


if __name__ == "__main__":
    main()
