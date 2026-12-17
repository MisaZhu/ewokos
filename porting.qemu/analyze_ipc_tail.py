"""Compare queued and automatic RPCs in test_ipc_router.py logs."""
import argparse
import re
from pathlib import Path


def samples(text):
    """Pair each maximum and slow count with the following percentile line."""
    config = pending = None
    rows = {}
    for line in text.splitlines():
        start = re.fullmatch(r"Testing (\d+k) with (\d+) cores", line)
        if start:
            if config:
                raise ValueError(f"unfinished benchmark for {config}")
            config = start.groups()
            continue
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
            for placement in (["same", "cross"] if int(config[1]) > 1 else ["same"]):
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
        if "stage" not in fields:
            if int(fields["posted"]) != int(fields["kicks"]) + int(fields["merged"]):
                raise ValueError(f"inconsistent IPI counters: {line}")
            continue
        bound = re.search(r"p99_us((?:<=|>)\d+)", line)
        if not bound or not int(fields["n"]):
            raise ValueError(f"invalid stage: {line}")
        yield (*config, fields["core"], fields["stage"], fields["n"],
               bound[1], fields["max_us"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("log", type=Path)
    parser.add_argument("--stages", action="store_true",
                        help="include cumulative per-core IPC stage bounds")
    args = parser.parse_args()
    try:
        text = args.log.read_text(errors="replace")
        runs = list(samples(text))
        details = list(stages(text)) if args.stages else []
        if args.stages and not details:
            raise ValueError("no Phase 13 stage counters")
        if not runs:
            raise ValueError("no fastbench samples")
    except (KeyError, ValueError) as exc:
        parser.error(f"invalid log: {exc}")
    print("page cores path n  auto vs queued (%)                  >1ms (queued/auto)")
    print("                   P50       P95       P99       max")
    for page, cores, placement, old, new in runs:
        delta = [100 * (new[k] / old[k] - 1) for k in ("p50_ns", "p95_ns", "p99_ns", "max_ns")]
        print(f"{page:4} {cores:>3} {placement:5} {old['n']:3}",
              " ".join(f"{v:+8.1f}" for v in delta),
              f"   {old['over_1ms']}/{new['over_1ms']}")


    if details:
        print("page cores cpu stage             n    P99(us)  max(us)")
        for page, cores, cpu, stage, n, bound, peak in details:
            print(f"{page:4} {cores:>4} {cpu:>3} {stage:14} {n:>6} {bound:>9} {peak:>8}")


if __name__ == "__main__":
    main()
