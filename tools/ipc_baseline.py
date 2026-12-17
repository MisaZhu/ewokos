"""Summarize complete ipcstress --bench runs from EwokOS serial logs."""
import argparse
import json
import re
import statistics
from pathlib import Path

SIZES = (64, 1024, 4096, 8192)
FIELDS = ("p50_ns", "p95_ns", "p99_ns")
HEADER = re.compile(r"machine=(\S+) arch=(\S+) cores=(\d+) page=(\d+) timer_hz=(\d+) fine=([01])")
SAMPLE = re.compile(r"bytes=(\d+) n=100 p50_ns=(\d+) p95_ns=(\d+) p99_ns=(\d+)")


def runs(text):
    platform = None
    rows = {}
    for line in text.splitlines():
        if "ipcperf: " not in line:
            continue
        value = line.split("ipcperf: ", 1)[1].strip()
        header = HEADER.fullmatch(value)
        if header:
            if platform:
                raise ValueError("interrupted benchmark")
            platform = header.groups()
            continue
        row = SAMPLE.fullmatch(value)
        if not row or not platform:
            raise ValueError(f"unexpected benchmark line {line!r}")
        size, *times = map(int, row.groups())
        if size != SIZES[len(rows)] or times != sorted(times):
            raise ValueError(f"invalid benchmark sample {line!r}")
        rows[size] = times
        if len(rows) == len(SIZES):
            yield platform, rows
            platform, rows = None, {}
    if platform:
        raise ValueError("incomplete benchmark")


def summarize(paths, target):
    groups = {}
    for path in paths:
        for key, values in runs(path.read_text(errors="replace")):
            groups.setdefault(key, []).append(values)
    if not groups:
        raise ValueError("no ipcperf records")
    for (machine, arch, cores, page, hz, fine), samples in groups.items():
        if target == "raspi5":
            if not machine.startswith(("raspberry-pi5", "raspberry-cm5")) or not arch.startswith("aarch64"):
                raise ValueError("expected Raspberry Pi 5 / CM5 board identification")
            if fine != "1" or not int(hz) or len(samples) < 5:
                raise ValueError("need five runs per board configuration with a fine clock")
        elif machine != "virt":
            raise ValueError("expected QEMU virt")
        yield dict(target=target, machine=machine, arch=arch, cores=int(cores),
                   page=int(page), timer_hz=int(hz), fine=bool(int(fine)),
                   runs=len(samples), samples_per_size_per_run=100,
                   median_of_run_percentiles={
                       size: {field: statistics.median(s[size][i] for s in samples)
                              for i, field in enumerate(FIELDS)} for size in SIZES})


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("raspi5", "qemu"), required=True)
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    try:
        print(json.dumps(list(summarize(args.logs, args.target)), indent=2))
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
