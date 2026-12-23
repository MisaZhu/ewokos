"""Summarize one boot per serial log. Preserve missing data as empty cells."""
import argparse
from collections import Counter, defaultdict
import csv
import json
import math
from pathlib import Path
import re

STAGES = "request fork external main runtime entry configured identified submit mapped frame waiting cancel cancelled failed error timeout".split()
CACHE = "enabled hits misses failed read_us transform_us exec_us".split()
FRAME = "seq out t_ms rects copy alloc area output_px compose_us wait_ms flush_ms result loops idle".split()
RESOURCE = "t_ms event uuid connections fds maps snapshots".split()
PATTERN = re.compile(r"\bP5_(START|FRAME|RESOURCE|COPY|CACHE)\s+([^\r\n]*)")


def quantiles(values):
    ordered = sorted(values)
    return {"n": len(ordered), **{
        f"p{p}": ordered[math.ceil(len(ordered)*p/100)-1] if ordered else None
        for p in (50, 95, 99, 100)}}


def launch(row, end, timeout):
    start = row.get("request")
    terminal = next((s for s in ("cancelled", "failed", "error", "timeout", "mapped")
                     if s in row), None)
    if terminal == "mapped" and start is not None and row["mapped"] >= start:
        row["to_map_ms"] = row["mapped"] - start
        if row.get("frame", -1) >= start:
            row["to_frame_ms"] = row["frame"] - start
        return "mapped"
    if terminal in ("failed", "error"):
        return "failed"
    if terminal == "cancelled":
        return "cancelled"
    if terminal == "timeout" or (not terminal and ("waiting" in row or
            (start is not None and end-start >= timeout))):
        return "timeout"
    return "missing"


def parse(text, label, timeout=15000):
    starts, frames, resources = {}, [], []
    errors = Counter()
    cache = {}
    end = 0
    copied = hits = misses = 0
    for line, raw in enumerate(text.splitlines(), 1):
        match = PATTERN.search(raw)
        if not match:
            continue
        kind, data = match.groups()
        fields = dict(re.findall(r"([a-z_]+)=([^\s]+)", data))
        try:
            if kind == "COPY":
                copied += int(fields["pixels"])
                continue
            if kind == "CACHE":
                if "id" in fields and int(fields["id"]):
                    cache[int(fields["id"])] = {"cache_"+k: int(fields[k]) for k in CACHE}
                hits += int(fields["hits"])
                misses += int(fields["misses"])
                continue
            t = int(fields["t_ms"])
            end = max(end, t)
            if kind == "START":
                app, ident, stage = fields["app"], int(fields["id"]), fields["stage"]
                if stage not in STAGES:
                    raise ValueError(stage)
                # Unregistered applications have no stable cross-process id.
                # Do not combine unrelated id=0 observations.
                key = (app, ident, line if not ident else 0)
                row = starts.setdefault(key, dict(run=label, app=app, id=ident, line=line))
                if stage in row:
                    errors["duplicate_stage"] += 1
                row.setdefault(stage, t)
                continue
            names = FRAME if kind == "FRAME" else RESOURCE
            row = {k: fields[k] if k == "event" else int(fields[k]) for k in names
                   if k!="output_px" or k in fields}
            row.update(run=label,line=line)
            if kind == "FRAME":
                rc = row["result"]
                row["status"] = "ok" if rc == 0 else "busy" if rc > 0 else "failed"
                frames.append(row)
            else:
                resources.append(row)
        except (ValueError, KeyError):
            errors["invalid_" + kind] += 1
    applications = defaultdict(list)
    for row in starts.values():
        row.update(cache.pop(row["id"], {}))
        row["status"] = launch(row, end, timeout)
        applications[row["app"]].append(row)
    if cache:
        errors["unmatched_cache"] = len(cache)
    # Per-sequence counters repeat on every affected output. Display wait
    # and flush durations are per output and include only accepted attempts.
    unique = {f["seq"]: f for f in frames}
    good = [f for f in frames if not f["result"]]
    summary = dict(
        startup={app: dict(status=dict(Counter(r["status"] for r in rows)),
                           **{k: quantiles(r[k] for r in rows if k in r)
                              for k in ("to_map_ms", "to_frame_ms", *("cache_"+k for k in CACHE))})
                 for app, rows in applications.items()},
        frames=dict(output_px=quantiles(f["output_px"] for f in good if "output_px" in f),
                    output_total=sum(f["output_px"] for f in good) if good and all("output_px" in f for f in good) else None,
                    status=dict(Counter(f["status"] for f in frames)),
                    missing_sequences=sum(max(0,b-a-1) for a,b in zip(sorted(unique),sorted(unique)[1:])),
                    **{k: quantiles(f[k] for f in unique.values())
                       for k in ("area", "copy", "compose_us")},
                    **{k: quantiles(f[k] for f in good)
                       for k in ("rects", "wait_ms", "flush_ms")},
                    totals={k: sum(f[k] for f in unique.values())
                            for k in ("copy", "area", "alloc", "loops", "idle")}),
        resources=dict(events=dict(Counter(r["event"] for r in resources)),
                       peak={k: max((r[k] for r in resources), default=None)
                             for k in ("connections", "fds", "maps", "snapshots")}),
        missing=[name for name,rows in (("startup",starts),("frames",frames),
                                         ("resources",resources)) if not rows],
        diagnostics=dict(errors), client_pixels=copied, cache_hits=hits, cache_misses=misses)
    return list(starts.values()), frames, resources, summary


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("logs", nargs="+", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout-ms", type=int, default=15000)
    args = parser.parse_args()
    if args.timeout_ms <= 0:
        parser.error("timeout must be positive")
    args.output.mkdir(parents=True, exist_ok=True)
    groups = [[], [], []]
    results = {}
    for index, path in enumerate(args.logs, 1):
        label = f"{index}-{path.parent.name}-{path.stem}"
        *tables, summary = parse(path.read_text(errors="replace"), label, args.timeout_ms)
        results[label] = summary
        for group, rows in zip(groups, tables):
            group.extend(rows)
    headers = [("startup", ["id","app","status","to_map_ms","to_frame_ms"]+STAGES+["cache_"+k for k in CACHE]),
               ("frames", FRAME+["status"]), ("resources", RESOURCE)]
    for (name, columns), rows in zip(headers, groups):
        with (args.output / (name+".csv")).open("w",newline="") as stream:
            writer = csv.DictWriter(stream,fieldnames=["run","line"]+columns)
            writer.writeheader()
            writer.writerows(rows)
    report = json.dumps(results,indent=2,sort_keys=True)
    (args.output / "summary.json").write_text(report+"\n")
    print(report)


if __name__ == "__main__":
    main()
