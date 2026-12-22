"""Compare test_nsh_scheduler logs and validate click-to-damage evidence.

Usage: python3 porting.qemu/report_nsh_scheduler.py before/scheduler after/scheduler --output scheduler.csv
Use --strict to fail if the new Switch run has idle callbacks, empty widget
batches, extra post-click repaints or unrelated post-click window activity.
Pre-click movement, focus and hover repaints are listed separately.
"""
import argparse
import csv
import json
from pathlib import Path
from statistics import median

from test_nsh_scheduler import frames


def summarize(folder, case):
    data = json.loads((folder/(case+".json")).read_text())
    records = data["clicks"]
    raw = frames((folder/(case+".log")).read_text(errors="replace"))
    if len(records) < 2 or not raw or raw[-1]["seq"] != len(records):
        raise ValueError(f"{folder}/{case}: missing clicks")
    if case == "multi" and not any(r["seq"] == 0 and r["window"] == 1 for r in raw):
        raise ValueError("Independent window did not render at startup")
    totals = dict(clicks=len(records), callbacks=0, secondary=0, batches=0,
                  empty=0, idle=0, preceding=0, extra_main=0)
    latency = []
    for i, click in enumerate(records, 1):
        rows = click["frames"]
        if (click["seq"] != i or click["observed"] != ("off" if i % 2 else "on")
                or not rows or any(r["seq"] != i for r in rows)):
            raise ValueError(f"Unexpected transition {i}")
        changed = [r for r in rows if r["window"] == 0 and r["batches"] > r["empty"]]
        if not changed or changed[0]["since_click_ns"] < changed[0]["render_ns"]:
            raise ValueError(f"Missing main window damage {i}")
        latency.append(changed[0]["since_click_ns"]/1e6)
        totals["callbacks"] += len(rows)
        totals["secondary"] += sum(r["window"] != 0 for r in rows)
        totals["extra_main"] += sum(r["window"] == 0 for r in rows)-1
        totals["batches"] += sum(r["batches"] for r in rows)
        totals["empty"] += sum(r["empty"] for r in rows)
        totals["idle"] += len(click["idle"])
        totals["preceding"] += len(click["preceding"])
    if any(v != data["summary"][k] for k, v in totals.items() if k != "extra_main"):
        raise ValueError(f"Inconsistent summary {folder}/{case}")
    if any(r["seq"] > 0 for r in raw) and [r for r in raw if r["seq"]] != [
        r for c in records for k in ("preceding", "frames", "idle") for r in c[k] if r["seq"]
    ]:
        raise ValueError(f"Unaccounted callbacks in {folder}/{case}")
    # This is instrumented event entry to render return, not presentation.
    return dict(case=case, **totals, click_to_render_median_ms=round(median(latency), 3),
                click_to_render_max_ms=round(max(latency), 3))


def compare(before, after):
    for case in ("single", "multi"):
        prior, current = (summarize(folder, case) for folder in (before, after))
        if prior["clicks"] != current["clicks"]:
            raise ValueError(f"Unpaired {case} sample count")
        yield dict(version="before", **prior)
        yield dict(version="after", **current)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("before", type=Path)
    parser.add_argument("after", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--strict", action="store_true")
    args = parser.parse_args()
    rows = list(compare(args.before, args.after))
    with args.output.open("w", newline="") as stream:
        writer = csv.DictWriter(stream, fieldnames=rows[0])
        writer.writeheader()
        writer.writerows(rows)
    for row in rows:
        print(json.dumps(row))
    if args.strict and any(r[k] for r in rows if r["version"] == "after"
                           for k in ("secondary", "empty", "idle", "extra_main")):
        raise SystemExit("Post-click scheduler gate failed")
