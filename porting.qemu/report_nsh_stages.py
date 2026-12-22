"""Summarize six batch-only runs per build, comparing matched Switch and xprocs.

Usage: python3 porting.qemu/report_nsh_stages.py dist/nsh-xwin/p4

stages.csv pools the final 50 valid AUDIT batch frames from each of three
runs. Render/phase P50 is the median, P95 is nearest rank. BENCH_LAT
distributions cannot be pooled from the logs, so all BENCH_OK and BENCH_LAT
values in stages.csv are medians of the three run-level fields. Inspect
stage-runs.csv and stage-frames.csv for individual runs and raw samples.
FPS measures bench throughput, not screen cadence. Heap peak is not RSS.
"""
import argparse
import csv
import json
from pathlib import Path
import re
from statistics import median

PHASES = ("visit", "selectors", "layout", "paint", "submit", "render")
SIDES = ("before", "after")
N = 50


def audit(rows):
    out = {"frames": len(rows), "local_frames": sum(r[0] for r in rows)}
    for index, phase in enumerate(PHASES, 1):
        times = sorted(r[index] for r in rows)
        out[phase+"_p50_us"] = median(times)
        out[phase+"_p95_us"] = times[(95*len(times)+99)//100-1]
        out[phase+"_max_us"] = times[-1]
    # The direct writer shifts some work from submit into paint.
    combined = sorted(r[4]+r[5] for r in rows)
    out["paint_submit_p50_us"] = median(combined)
    out["paint_submit_p95_us"] = combined[(95*len(combined)+99)//100-1]
    out["layout_over_1500us"] = sum(r[3] > 1500 for r in rows)
    out["render_over_5000us"] = sum(r[6] > 5000 for r in rows)
    return out


def parse(path, app):
    lines = path.read_text(errors="replace").splitlines()
    samples, tags = [], {}
    invalid = 0
    for line in lines:
        if "AUDIT batch " in line:
            try:
                row = json.loads(line.split("AUDIT batch ", 1)[1])
            except ValueError:
                row = None
            if (isinstance(row, list) and len(row) == 7
                    and all(type(x) is int and x >= 0 for x in row)
                    and row[0] in (0, 1) and row[-1] > 0):
                samples.append(row)
            else:
                invalid += 1
        match = re.search(r"\bBENCH_(OK|LAT|DONE) (.*)", line)
        if not match:
            continue
        fields = dict(re.findall(r"(\w+)=([^\s]+)", match[2]))
        if match[1] != "DONE" and fields.get("mode") != "batch":
            continue
        key = fields["stage"] if match[1] == "LAT" else match[1]
        if key in tags:
            raise ValueError(f"{path}: duplicate {key}")
        tags[key] = fields
    if len(samples) < N:
        raise ValueError(f"{path}: only {len(samples)} valid frames")
    if any(key not in tags for key in ("OK", "DONE", "dispatch_return", "consumed")):
        raise ValueError(f"{path}: incomplete benchmark")
    ok = tags["OK"]
    if (ok["app"] != app or int(ok["n"]) != N or tags["DONE"]["app"] != app
            or tags["DONE"]["result"] != "0"):
        raise ValueError(f"{path}: failed or unexpected benchmark")
    bench = dict(launch_us=int(ok["launch_us"]), elapsed_us=int(ok["elapsed_us"]),
                 throughput_fps=int(ok["fps_x100"])/100,
                 window_cpu_pct=int(ok["window_cpu_x100"])/100,
                 heap_peak_bytes=int(ok["heap_peak_bytes"]))
    for stage in ("dispatch_return", "consumed"):
        for field in ("median_us", "p95_us", "max_us"):
            bench[stage+"_"+field] = int(tags[stage][field])
    info = dict(invalid_audits=invalid, warmup=len(samples)-N, asynchronous=ok["async"],
                first=ok["first"], pixels=ok["pixels"])
    if invalid:
        print(f"warning: {path} contains {invalid} invalid audit lines")
    return samples[-N:], bench, info


def emit(path, rows):
    with path.open("w", encoding="utf-8-sig", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=list(rows[0]))
        writer.writeheader()
        writer.writerows(rows)


def report(root):
    runs, frames, comparison = [], [], []
    for app in ("switch", "xprocs"):
        metrics = {}
        for side in SIDES:
            pooled, values = [], []
            for run in (1, 2, 3):
                path = root/side/f"stage{run}"/f"{app}-batch-only.log"
                data, bench, info = parse(path, app)
                pooled.extend(data)
                values.append(bench)
                label = dict(app=app, side=side, run=run)
                runs.append(dict(**label, **info, **audit(data), **bench))
                for index, row in enumerate(data, 1):
                    times = {k+"_us": t for k, t in zip(PHASES, row[1:])}
                    times["paint_submit_us"] = times["paint_us"] + times["submit_us"]
                    frames.append(dict(**label, index=index, local=row[0], **times))
            metrics[side] = audit(pooled)
            metrics[side].update({"run_median_"+k: median(r[k] for r in values)
                                  for k in values[0]})
            print(app, side, metrics[side])
        for key, before in metrics["before"].items():
            after = metrics["after"][key]
            comparison.append(dict(app=app, metric=key, before=before, after=after,
                                   delta=round(after-before, 4),
                                   delta_pct=round(100*(after-before)/before, 2) if before else None))
    emit(root/"stages.csv", comparison)
    emit(root/"stage-runs.csv", runs)
    emit(root/"stage-frames.csv", frames)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    report(parser.parse_args().root)
