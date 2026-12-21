"""Pair Gallery and xprocs diagnostic runs, retaining partial measurements.

Reported latency is QMP input to the next observed content change before
another event. Animated scenes can update independently; use the companion
semantic test to judge the interaction and don't infer causality here.
"""
import argparse
import csv
import json
import math
from pathlib import Path
import statistics


def percentile(values, q):
    return sorted(values)[math.ceil(q * len(values))-1] if values else None


def read(path):
    return json.loads(path.read_text())


def metrics(path, action, xp=False):
    trace = read(path.with_suffix(".ramfb.json"))
    events, frames = trace["events"], trace["frames"]
    start = events[0][0]
    end = trace["end"]
    published = [f for f in frames if start <= f[0] < end]
    changes = [f[0] for f in published if f[4]]
    pre = sum(start-500000 <= f[0] < start and f[4] for f in frames)
    # A click fires on release. Keys, hover and drag have distinct triggers.
    trigger = "move" if action.get("hover") else "key" if action.get("keys") or action.get("hold") else "left-"
    trials = []
    for i,(stamp,kind) in enumerate(events):
        if kind != trigger:
            continue
        until = events[i+1][0] if i+1 < len(events) else end
        gap = next((t-stamp for t in changes if stamp <= t < until), None)
        trials.append(gap)
        if not xp:
            break
    delays = [x for x in trials if x is not None]
    result = dict(trigger=trigger, triggers=len(trials), timed=len(delays),
                  first_change_ms=round(statistics.median(delays)/1000,3) if delays else None,
                  last500ms_pre_changes=pre, seconds=round((end-start)/1e6,3),
                  changes=len(changes), content_fps=round(len(changes)*1e6/(end-start),2),
                  published=len(published), missed=missing(published),
                  qemu_surfaces=path.with_suffix(".surface").read_text().count("2560x1440"))
    dragfile = path.with_suffix(".drag.json")
    if not dragfile.exists():
        return result
    drag = read(dragfile)
    start, end = drag["events"][0][0], drag["events"][-2][0]
    pubs = [f for f in drag["frames"] if start <= f[0] <= end]
    moved = [f for f in pubs if f[4]]
    gaps = [b[2]-a[2] for a,b in zip(moved,moved[1:])]
    elapsed = (end-start)/1e6
    result.update(drag_seconds=round(elapsed,4), drag_changes=len(moved),
                  drag_fps=round(len(moved)/elapsed,2), drag_publish_fps=round(len(pubs)/elapsed,2),
                  drag_missed=missing(pubs), drag_p95_us=percentile(gaps,.95),
                  drag_max_us=max(gaps,default=None), drag_over25ms=sum(g > 25000 for g in gaps),
                  drag_first_ms=round((moved[0][0]-start)/1000,3) if moved else None)
    return result


def missing(frames):
    return frames[-1][1]-frames[0][1]+1-len(frames) if frames else None


def rows(root, xp):
    data = {}
    for line in (root/"pages.jsonl").read_text().splitlines():
        page = json.loads(line)
        name = page["name"]
        if name in data:
            raise ValueError(f"Duplicate {name}")
        row = data[name] = {"error":page.get("error") or "", "drag_error":page.get("drag",{}).get("error","")}
        if page.get("display"):
            row.update(metrics(root/page["image"],page["action"]))
    if xp:
        row = data["xprocs"] = metrics(xp/"serial.log",{},True)
        row["error"] = "" if "XPROCS_DONE" in (xp/"serial.log").read_text(errors="replace") else "incomplete"
        row["drag_error"] = "" if (xp/"serial.drag.json").exists() else "missing"
    return data


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("before",type=Path)
    p.add_argument("after",type=Path)
    p.add_argument("--xp-before",type=Path)
    p.add_argument("--xp-after",type=Path)
    p.add_argument("--output",type=Path, required=True)
    args = p.parse_args()
    a,b = rows(args.before,args.xp_before),rows(args.after,args.xp_after)
    names = sorted(set(a)|set(b))
    keys = list(dict.fromkeys(k for r in [*a.values(), *b.values()] for k in r))
    with args.output.open("w",encoding="utf-8-sig",newline="") as f:
        w = csv.writer(f)
        w.writerow(["name"]+[k+"_"+s for k in keys for s in ("before","after")])
        for n in names:
            w.writerow([n]+[d.get(n,{"error":"missing"}).get(k) for k in keys for d in [a,b]])
    for label,d in [("before",a),("after",b)]:
        print(label,len(d),"errors",[(n,r.get("error"),r.get("drag_error")) for n,r in d.items() if r.get("error") or r.get("drag_error")])
    for k in ["content_fps","drag_fps","drag_publish_fps","drag_p95_us","first_change_ms"]:
        paired = [n for n in names if n != "xprocs" and all(
            n in d and not d[n]["error"] and d[n].get(k) is not None and
            (not k.startswith("drag_") or not d[n]["drag_error"]) and
            (k!="first_change_ms" or not d[n]["last500ms_pre_changes"]) for d in [a,b])]
        if paired:
            print(k,len(paired),"paired Gallery medians",*[statistics.median(d[n][k] for n in paired) for d in [a,b]])


if __name__ == "__main__":
    main()
