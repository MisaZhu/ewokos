"""Usage: python3 porting.qemu/report_nsh_p3.py dist/nsh-xwin/p3

Use the P2 trigger and timing definitions. An autonomous pre-change or
a skipped sequence is a warning, not evidence of an input response.
Disjoint long-gap classes are assigned in order of evidence. Missing
samples make attribution impossible. A repeated crop need not mean that
the compositor stalled (e.g. a pointer reversal).
"""
import argparse
import csv
import json
from collections import Counter
from pathlib import Path
from statistics import median

from report_nsh_ramfb import rows

TARGETS = ("Collapsing header", "ColorPicker", "HoverCard", "Notifications",
           "Pagination", "Popover", "Progress", "SplitView", "Storage",
           "Styles", "Switch", "Tray", "Tree", "Video", "WebView", "Windows")
SIDES = ("before", "after")
RUNS = ("early1", "early2", "pages")
CATEGORIES = ("missing_sequence", "repeated_crop", "publication_gap")


def write(path, data, fields=None):
    with path.open("w", encoding="utf-8-sig", newline="") as f:
        w = csv.DictWriter(f, fieldnames=fields or list(data[0]))
        w.writeheader()
        w.writerows(data)


def responses(tables):
    for name in TARGETS:
        out = dict(name=name)
        warnings = []
        for side in SIDES:
            values = []
            for run in RUNS:
                row = tables[side, run][name]
                label = side+"_"+run
                ms = row.get("first_change_ms")
                if row["error"] or ms is None:
                    warnings.append(label+" incomplete")
                    ms = None
                else:
                    values.append(ms)
                out[label+"_ms"] = ms
                out[label+"_pre_changes"] = row.get("last500ms_pre_changes")
                out[label+"_missed"] = row.get("missed")
                if row.get("last500ms_pre_changes"):
                    warnings.append(label+" autonomous")
                if row.get("missed"):
                    warnings.append(label+" missed")
            out[side+"_median_ms"] = median(values) if len(values)==3 else None
        a,b = (out[s+"_median_ms"] for s in SIDES)
        out["delta_ms"] = round(b-a,3) if None not in (a,b) else None
        out["warnings"] = ", ".join(warnings)
        yield out


def classify(frames):
    """Bound a gap by successive visible changes, as in report_nsh_ramfb."""
    previous = None
    for index, frame in enumerate(frames):
        if not frame[4]:
            continue
        first = previous
        previous = index
        if first is None or frame[2]-frames[first][2] <= 25000:
            continue
        samples = frames[first:index+1]
        a = samples[0]
        missed = frame[1]-a[1] - (index-first)
        intervals = [r[2]-l[2] for l,r in zip(samples,samples[1:]) if r[1]==l[1]+1]
        # Preserve evidence for mixed cases. Only adjacent sequence numbers
        # establish that the interval between actual publishes exceeded 25ms.
        cause = ("missing_sequence" if missed else
                 "repeated_crop" if len(samples)>2 else "publication_gap")
        yield dict(category=cause, begin_seq=a[1], end_seq=frame[1],
                   guest_gap_us=frame[2]-a[2], host_gap_us=frame[0]-a[0],
                   missed=missed, unchanged_observed=len(samples)-2,
                   max_consecutive_publish_us=max(intervals,default=None),
                   confirmed_publish_over25ms=sum(v>25000 for v in intervals))


def gaps(root, tables):
    details, counts = [], []
    for side in SIDES:
        folder = root/side/"pages"
        pages = tables[side,"pages"]
        for page in sorted(map(json.loads,(folder/"pages.jsonl").read_text().splitlines()),
                           key=lambda p:p["name"]):
            name = page["name"]
            item = pages[name]
            if item["error"] or item["drag_error"]:
                raise ValueError(f"{side} {name} failed interaction or drag")
            path = (folder/page["image"]).with_suffix(".drag.json")
            trace = json.loads(path.read_text())
            begin, end = trace["events"][0][0], trace["events"][-2][0]
            samples = [fr for fr in trace["frames"] if begin<=fr[0]<=end]
            if any(b[1]<=a[1] or b[2]<=a[2] for a,b in zip(samples,samples[1:])):
                raise ValueError(f"invalid ordering in {path}")
            data = list(classify(samples))
            if len(data)!=item["drag_over25ms"]:
                raise ValueError(f"gap total differs from P2 for {path}")
            cnt = Counter(r["category"] for r in data)
            counts.append(dict(side=side, name=name, drag_fps=item["drag_fps"],
                               drag_missed=item["drag_missed"], over25ms=len(data),
                               **{k:cnt[k] for k in CATEGORIES},
                               confirmed_publish_over25ms=sum(r["confirmed_publish_over25ms"] for r in data)))
            details.extend(dict(side=side,name=name,**r) for r in data)
        print(side,{k:sum(row[k] for row in counts if row["side"]==side)
                    for k in ("over25ms",*CATEGORIES,"confirmed_publish_over25ms")})
    write(root/"drag-gaps.csv",counts)
    write(root/"drag-gaps-detail.csv",details,["side","name","category","begin_seq","end_seq",
          "guest_gap_us","host_gap_us","missed","unchanged_observed","max_consecutive_publish_us",
          "confirmed_publish_over25ms"])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    root = parser.parse_args().root
    tables = {(s,r):rows(root/s/r,None) for s in SIDES for r in RUNS}
    a,b = (tables[s,"pages"].keys() for s in SIDES)
    if len(a)!=75 or a!=b:
        raise ValueError("expected 75 matching Gallery pages")
    data = list(responses(tables))
    write(root/"first16.csv",data)
    paired = [r for r in data if r["delta_ms"] is not None]
    print("paired",len(paired),"warnings",sum(bool(r["warnings"]) for r in data),
          "faster",sum(r["delta_ms"]<0 for r in paired),
          "slower",sum(r["delta_ms"]>0 for r in paired))
    if paired:
        print("medians",*[median(r[s+"_median_ms"] for r in paired) for s in SIDES])
    gaps(root,tables)


if __name__=="__main__":
    main()
