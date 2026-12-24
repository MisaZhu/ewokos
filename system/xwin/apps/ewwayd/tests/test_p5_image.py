"""Exercise the published Wayland disk as-is with an ephemeral QEMU overlay."""
import argparse
import csv
import json
from pathlib import Path
import re
import subprocess
import sys
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import click, qmp


def exercise(proc, args, serial):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP greeting")
    qmp(proc, "qmp_capabilities")
    mapped = "SHELL_WINDOW 2 1 "
    closed = "SHELL_WINDOW 2 0 "
    ready = "NSH_WL_READY 0 "
    sent = "SHELL_LAUNCH 2\n"

    def read():
        if proc.poll() is not None:
            raise RuntimeError("QEMU exited")
        data = serial.read_text(errors="replace")
        for marker in ("SHELL_EXEC_FAIL", "SHELL_FORK_FAIL", "EWWAYD_REJECT",
                       "WL_NATIVE_FAILED", "NSH_WL_FAIL", "WL_SESSION_FAILED"):
            if marker in data:
                raise RuntimeError(marker)
        return data

    def wait(marker, count=1):
        until = time.monotonic() + args.timeout
        while time.monotonic() < until:
            data = read()
            if data.count(marker) >= count:
                return time.monotonic()
            time.sleep(.005)
        raise TimeoutError(f"Missing {marker!r} occurrence {count}")

    def launch():
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": "f4"}], **{"hold-time": 60})

    def unique(cycle):
        data = read()
        if data.count(mapped) != cycle or data.count(sent) != cycle:
            raise RuntimeError(f"Unexpected launch or window count at cycle {cycle}")

    wait("WL_NATIVE uid=100 xdev=absent")
    wait("SHELL_READY 2560x1440")
    wait("EWWAYD_READY")
    with (args.output / "timings.csv").open("w", newline="") as f:
        writer = csv.writer(f)
        writer.writerow(["cycle", "cache", "accel", "f4_to_window_ms", "f4_to_ready_ms", "repeat"])
        for i in range(1, args.cycles + 1):
            start = time.monotonic()
            launch()
            mapped_at = wait(mapped, i)
            ready_at = wait(ready, i)
            elapsed = [round((t - start) * 1000, 2) for t in (mapped_at, ready_at)]
            time.sleep(.2)
            for _ in range(args.repeat):
                launch()
                time.sleep(.2)
            unique(i)
            coords = re.findall(mapped + r"(\d+) (\d+) (\d+) (\d+)", read())
            x, y, w, _ = map(int, coords[-1])
            click(proc, (x + w - 12, y - 12))
            wait(closed, i)
            wait("NSH_WL_CLOSE status=0", i)
            time.sleep(.25)
            unique(i)
            writer.writerow([i, "cold" if i == 1 else "warm", "hvf" if args.hvf else "tcg",
                             *elapsed, args.repeat])
            f.flush()
            print(f"cycle={i} window_ms={elapsed[0]} ready_ms={elapsed[1]}", flush=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=PORT / "system/root_aarch64_wayland.img")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--cycles", type=int, default=1)
    parser.add_argument("--repeat", type=int, default=0)
    parser.add_argument("--timeout", type=int, default=120)
    args = parser.parse_args()
    if args.cycles < 1 or args.repeat < 0 or args.timeout < 1:
        parser.error("Expected positive cycles and timeout, non-negative repeat")
    args.output.mkdir(parents=True, exist_ok=True)
    serial = args.output / "serial.log"
    serial.write_text("")
    accel, cpu = ("hvf", "host") if args.hvf else ("tcg", "max")
    disk = str(args.image.resolve(strict=True)).replace(",", ",,")
    cmd = ["qemu-system-aarch64", "-M", f"virt,highmem=on,gic-version=3,accel={accel}",
           "-cpu", cpu, "-m", "1024", "-smp", "4", "-display", "none",
           "-serial", f"file:{serial}", "-qmp", "stdio", "-device", "ramfb",
           "-kernel", args.kernel, "-drive", f"file={disk},format=raw,id=blk0,if=none,snapshot=on",
           "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
           "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device"]
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, args, serial)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
    print("PASS published image launch, deduplication and close")


if __name__ == "__main__":
    main()
