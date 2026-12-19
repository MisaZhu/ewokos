"""Compare queued and automatic RPCs in test_ipc_router.py logs."""
import argparse
import re
import sys
from pathlib import Path
from statistics import median


def samples(text):
    """Pair each maximum and slow count with the following percentile line."""
    config = last = pending = None
    rows = {}
    for line in text.splitlines():
        start = re.fullmatch(r"Testing (\d+k) with (\d+) cores", line)
        if start:
            if config:
                raise ValueError(f"unfinished benchmark for {config}")
            config = last = start.groups()
            continue
        if line == "fastbench: start":
            if rows or pending:
                raise ValueError("interrupted fastbench run")
            if config is None:
                config = last
        if not config or not line.startswith("fastbench: "):
            continue
        fields = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
        if "max_ns" in fields:
            if pending is not None:
                raise ValueError("missing percentile line")
            pending = fields
        elif "p99_ns" in fields:
            _, placement, mode, *_ = line.split()
            key = placement, mode
            if pending is None or key in rows:
                raise ValueError(f"missing maximum or duplicate sample for {key}")
            row = {**pending, **fields}
            if not (0 < row["p50_ns"] <= row["p95_ns"] <= row["p99_ns"] <= row["max_ns"]
                    and 0 <= row["over_1ms"] <= row["n"]):
                raise ValueError(f"inconsistent sample for {key}")
            rows[key] = row
            pending = None
        elif line == "fastbench: PASS":
            paths = ["same", "cross"] if int(config[1]) > 1 else ["same"]
            if pending or rows.keys() != {(path, mode) for path in paths for mode in ("queued", "auto")}:
                raise ValueError(f"unexpected or incomplete benchmark for {config}")
            for placement in paths:
                old, new = (rows[placement, mode] for mode in ("queued", "auto"))
                if old["n"] != new["n"]:
                    raise ValueError("sample counts differ")
                yield (*config, placement, old, new)
            rows.clear()
            config = None
    if config or pending is not None:
        raise ValueError("unfinished fastbench run")


def stages(text):
    """Keep stage distributions separate from the 100-sample RPC series."""
    config = None
    for line in text.splitlines():
        start = re.fullmatch(r"Testing (\d+k) with (\d+) cores", line)
        if start:
            config = start.groups()
        if not config or not line.startswith("ipcstat: core="):
            continue
        fields = dict(re.findall(r"(\w+)=(\w+)", line))
        if "shard_calls" in fields:
            if not all(fields.get(k, "").isdigit() for k in ("shard_calls", "shard_replies", "fallback")):
                raise ValueError(f"invalid shard counters: {line}")
            continue
        if "stage" not in fields:
            if int(fields["posted"]) != int(fields["kicks"]) + int(fields["merged"]):
                raise ValueError(f"inconsistent IPI counters: {line}")
            continue
        bound = re.search(r"p99_us((?:<=|>)\d+)", line)
        if not bound or not int(fields["n"]):
            raise ValueError(f"invalid stage: {line}")
        yield (*config, fields["core"], fields["stage"], fields["n"],
               bound[1], fields["max_us"])


def series(runs):
    """Summarize per-run tails without treating percentiles as raw samples."""
    groups = {}
    for page, cores, placement, queued, auto in runs:
        for mode, row in (("queued", queued), ("auto", auto)):
            groups.setdefault((page, cores, placement, mode), []).append(row)
    for key, rows in groups.items():
        if len(rows) < 2:
            continue
        values = [r["p99_ns"] for r in rows]
        center = median(values)
        mad = median(abs(v - center) for v in values)
        slow = sum(r["over_1ms"] for r in rows)
        n = sum(r["n"] for r in rows)
        yield (*key, len(rows), center, mad, max(values), slow, n)


def host_series(text):
    """Join each complete guest batch to its Linux observation window."""
    for block in re.split(r"(?m)(?=^Testing \d+k with \d+ cores$)", text):
        if not block.startswith("Testing "):
            continue
        windows = {}
        for line in block.splitlines():
            m = re.fullmatch(r"host: run=(\d+) (same|cross) (queued|auto) (.+)", line)
            if not m:
                continue
            key = (int(m[1]), m[2], m[3])
            if key in windows:
                raise ValueError(f"duplicate host window {key}")
            windows[key] = dict(re.findall(r"(\w+)=(\d+)", m[4]))
        run = 0
        for page, cores, path, queued, auto in samples(block):
            if path == "same":
                run += 1
            for mode, row in (("queued", queued), ("auto", auto)):
                fields = windows.pop((run, path, mode), None)
                if fields is None:
                    raise ValueError(f"missing host window {run} {path} {mode}")
                yield page, cores, run, path, mode, row["p99_ns"], fields
        if windows:
            raise ValueError("host windows without guest samples")


def rpc_groups(runs):
    groups = {}
    for page, cores, path, queued, auto in runs:
        if not int(cores) or not int(page[:-1]):
            raise ValueError("invalid core count or page size")
        for mode, row in (("queued", queued), ("auto", auto)):
            if row["n"] != 100:
                raise ValueError("expected 100 samples per fastbench run")
            groups.setdefault((page, cores, path, mode), []).append(row["p99_ns"])
    return {key: (len(values), median(values)) for key, values in groups.items()}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--stages", action="store_true",
                        help="include cumulative per-core IPC stage bounds")
    parser.add_argument("--host", action="store_true",
                        help="join guest P99s with --host-stats observations")
    parser.add_argument("--baseline", type=Path, help="reference fastbench log")
    parser.add_argument("--max-p99-regression-pct", type=float,
                        help="fail if any median P99 increases by more than this percentage")
    args = parser.parse_args()
    if (args.baseline is None) != (args.max_p99_regression_pct is None):
        parser.error("--baseline and --max-p99-regression-pct must be used together")
    passed = True
    try:
        text = args.log.read_text(errors="replace")
        runs = list(samples(text))
        windows = list(host_series(text)) if args.host else []
        details = list(stages(text)) if args.stages else []
        if args.stages and not details:
            raise ValueError("no Phase 13 stage counters")
        if not runs:
            raise ValueError("no fastbench samples")
        if args.baseline:
            sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
            from ipc_regression import check_p99
            before = args.baseline.read_text(errors="replace")
            if any("FAIL" in log or "abort!!" in log for log in (before, text)):
                raise ValueError("guest failure in benchmark log")
            passed = check_p99(rpc_groups(samples(before)), rpc_groups(runs),
                               args.max_p99_regression_pct)
    except (OSError, KeyError, ValueError) as exc:
        parser.error(f"invalid log: {exc}")
    print("page cores path n  auto vs queued (%)                  >1ms (queued/auto)")
    print("                   P50       P95       P99       max")
    for page, cores, placement, old, new in runs:
        delta = [100 * (new[k] / old[k] - 1) for k in ("p50_ns", "p95_ns", "p99_ns", "max_ns")]
        print(f"{page:4} {cores:>3} {placement:5} {old['n']:3}",
              " ".join(f"{v:+8.1f}" for v in delta),
              f"   {old['over_1ms']}/{new['over_1ms']}")


    grouped = list(series(runs))
    if grouped:
        print("page cores path  mode   runs  P99 median/MAD/worst (ms)    >1ms")
        for page, cores, path, mode, count, center, mad, worst, slow, n in grouped:
            print(f"{page:4} {cores:>4} {path:5} {mode:6} {count:4} "
                  f"{center/1e6:9.3f} {mad/1e6:7.3f} {worst/1e6:9.3f}  {slow}/{n}")
    if windows:
        print("page cores run path  mode   P99(ms) wall(us) throttle# throttled(us) cpu0_wait(us) cpu1_wait(us)")
        for page, cores, run, path, mode, p99, fields in windows:
            values = [fields.get(k, "-") for k in ("wall", "nr_throttled", "throttled_usec",
                                                   "cpu0_wait", "cpu1_wait")]
            print(f"{page:4} {cores:>4} {run:3} {path:5} {mode:6} {p99/1e6:7.3f} "
                  + " ".join(v.rjust(n) for v, n in zip(values, (8, 9, 13, 13, 13))))
    if details:
        print("page cores cpu stage             n    P99(us)  max(us)")
        for page, cores, cpu, stage, n, bound, peak in details:
            print(f"{page:4} {cores:>4} {cpu:>3} {stage:14} {n:>6} {bound:>9} {peak:>8}")

    if not passed:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
