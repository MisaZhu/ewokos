"""Pair P4 layout diagnostics. Run with a root containing before/ and after/.

Timing is the measured layout and reflow section only. Gallery samples span
the first NSH_HIT to first subsequent NSH_RESULT, exclusive. 'result' uses
only the last such sample. xprocs uses every seq>0 sample, including timers.
Uninstrumented paths never count as zero-time layout frames.
"""
import argparse
import csv
import json
from pathlib import Path
import re

FIELDS = ("seq ns calls rows boxes input_ns compute_ns output_ns "
          "created removed moved updated rebuilds measures rejected").split()
PATTERN = re.compile(r"NSH_LAYOUT\s+" + r"\s+".join([r"(\d+)"] * len(FIELDS)) + r"\s*$")
SIDES = ("before", "after")
PHASES = ("startup", "interaction", "result")


def nearest(samples, percent):
    return sorted(samples)[(len(samples) * percent + 99) // 100 - 1]


def stats(frames):
    times = [r["ns"] for r in frames]
    summary = {"n": len(times)}
    for q in (50, 95, 100):
        summary["max_us" if q == 100 else f"p{q}_us"] = nearest(times, q)/1000 if times else None
    summary["over1500us"] = sum(t > 1500000 for t in times) if times else None
    for field in FIELDS[2:]:
        values = [r[field] for r in frames]
        if field.endswith("_ns"):
            summary[field[:-3]+"_p95_us"] = nearest(values, 95)/1000 if values else None
        else:
            summary[field] = sum(values) if values else None
    return summary


def collect(path, name, page):
    samples = {phase: [] for phase in PHASES}
    warnings = []
    xp = name == "xprocs"
    if not path.is_file():
        return samples, "missing log"
    if page.get("error"):
        warnings.append(str(page["error"]))
    hit = result = False
    for lineno, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
        if not xp:
            if "NSH_HIT " in line:
                hit = True
            if hit and "NSH_RESULT " in line:
                result = True
                break
        if "NSH_LAYOUT " not in line:
            continue
        m = PATTERN.search(line)
        if not m:
            warnings.append(f"malformed line {lineno}")
            continue
        frame = dict(zip(FIELDS, map(int, m.groups())))
        phase = "interaction" if (frame["seq"] > 0 if xp else hit) else "startup"
        samples[phase].append(frame)
    if not xp:
        if not hit:
            warnings.append("no NSH_HIT")
        if not result:
            warnings.append("no NSH_RESULT")
        if not result or name == "Sound":
            samples["interaction"].clear()
        samples["result"] = samples["interaction"][-1:]
    if not samples["interaction"]:
        warnings.append("no interaction layout sample")
    return samples, " | ".join(warnings)


def load(base):
    pages = {}
    folder = base/"pages"
    for line in (folder/"pages.jsonl").read_text().splitlines():
        p = json.loads(line)
        name = p["name"]
        if name in pages:
            raise ValueError(f"{folder}: duplicate {name}")
        log = (folder/p.get("image", "")).with_suffix(".log") if p.get("image") else None
        if log is None:
            log = next((f for f in folder.glob("*.log") if f.stem[3:] == name), folder/"missing")
        pages[name] = (p, *collect(log, name, p))
    status = base/"xp.log"
    lines = status.read_text(errors="replace").splitlines() if status.exists() else []
    result = next((line for line in lines if line.startswith("XPROCS_OK ")), "")
    hits = [{"kind": m[1], "control": m[2], "events": int(m[3])}
            for line in lines if (m := re.fullmatch(r"(press|scroll|key|drag|hover) (\w+) (\d+)", line))]
    xp = dict(loaded=bool(result), error="" if result else "XPROCS_OK not confirmed",
              observed=result, hits=hits,
              action=[line for line in lines if re.fullmatch(r"\d+-[\w-]+", line)])
    pages["xprocs"] = (xp, *collect(base/"xp"/"serial.log", "xprocs", xp))
    return pages


def emit(path, rows):
    with path.open("w", encoding="utf-8-sig", newline="") as f:
        out = csv.DictWriter(f, fieldnames=list(rows[0]))
        out.writeheader()
        out.writerows(rows)


def report(root):
    data = {s: load(root/s) for s in SIDES}
    names = sorted(set(data["before"]) | set(data["after"]))
    if len(names) != 76:
        raise ValueError(f"expected 75 Gallery pages plus xprocs, found {len(names)}")
    output, detail, totals = [], [], []
    missing = ({}, {phase: [] for phase in PHASES}, "missing page")
    for name in names:
        pair = [data[s].get(name, missing) for s in SIDES]
        row = dict(name=name)
        for key in ("before_sha256", "sha256"):
            a, b = [v[0].get(key) for v in pair]
            row[key+"_equal"] = (a == b) if a and b else None
        for side, (p, samples, warnings) in zip(SIDES, pair):
            row[side+"_passed"] = bool(p.get("loaded") and not p.get("error") and p.get("hits")
                                       and "observed" in p)
            row[side+"_action"] = json.dumps(p.get("action"), ensure_ascii=False)
            row[side+"_observed"] = p.get("observed")
            row[side+"_hits"] = json.dumps(p.get("hits"), ensure_ascii=False)
            row[side+"_hit_count"] = sum(h.get("events", 1) for h in p.get("hits", []))
            row[side+"_warning"] = warnings
            for phase in PHASES:
                for k, v in stats(samples[phase]).items():
                    row[f"{side}_{phase}_{k}"] = v
                if phase != "result":
                    for index, frame in enumerate(samples[phase], 1):
                        detail.append(dict(name=name, side=side, phase=phase, index=index, **frame))
        output.append(row)
    for side in SIDES:
        for app, phases in (("gallery", PHASES), ("xprocs", PHASES[:2])):
            for phase in phases:
                groups = [s[phase] for n, (p, s, _) in data[side].items()
                          if (n == "xprocs") == (app == "xprocs") and not p.get("error") and s[phase]]
                values = stats([item for group in groups for item in group])
                totals.append(dict(side=side, app=app, phase=phase, pages=len(groups), **values))
                print(side, app, phase, "pages", len(groups), values)
    emit(root/"layout.csv", output)
    emit(root/"layout-summary.csv", totals)
    if detail:
        emit(root/"layout-frames.csv", detail)
    for r in output:
        if any(r[s+"_warning"] for s in SIDES):
            print(r["name"], *(r[s+"_warning"] for s in SIDES))


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    report(parser.parse_args().root)
