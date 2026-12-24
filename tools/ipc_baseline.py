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


def summarize(paths, target, strict=False):
    groups = {}
    for path in paths:
        text = path.read_text(errors="replace")
        if strict and ("ipcperf: " not in text or "FAIL" in text or "abort!!" in text):
            raise ValueError(f"empty or failed benchmark in {path}")
        for key, values in runs(text):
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


def board_groups(records):
    groups = {}
    for row in records:
        config = tuple(row[field] for field in ("machine", "arch", "cores", "page", "timer_hz", "fine"))
        for size, timings in row["median_of_run_percentiles"].items():
            groups[(*config, size)] = (row["runs"], timings["p99_ns"])
    return groups


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--target", choices=("raspi5", "qemu"), required=True)
    parser.add_argument("logs", type=Path, nargs="+")
    parser.add_argument("--baseline", type=Path, action="append",
                        help="reference serial log, repeat for multiple files")
    parser.add_argument("--max-p99-regression-pct", type=float,
                        help="fail if any median P99 increases by more than this percentage")
    args = parser.parse_args()
    if (args.baseline is None) != (args.max_p99_regression_pct is None):
        parser.error("--baseline and --max-p99-regression-pct must be used together")
    try:
        current = list(summarize(args.logs, args.target, strict=bool(args.baseline)))
        passed = True
        if args.baseline:
            from ipc_regression import check_p99
            reference = summarize(args.baseline, args.target, strict=True)
            passed = check_p99(board_groups(reference), board_groups(current),
                               args.max_p99_regression_pct)
        print(json.dumps(current, indent=2))
        if not passed:
            raise SystemExit(1)
    except (OSError, ValueError) as exc:
        parser.error(str(exc))
