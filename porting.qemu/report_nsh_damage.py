"""Audit P7_FLIP and P7_DRAW streams in before/after trace/*.log and
regions/serial.log. Count main NSH workspace flips after the first
NSH_HIT (or first P7_REGIONS step) until EOF, including timer frames.
Count a draw only after a same-workspace flip in that interval. DRAW has
no version so counts are not one-to-one pairing. Check ALL mismatch markers,
including startup. No pixel count is a measure of end-to-end frame rate.
"""
import argparse
import csv
import json
from pathlib import Path
import re


def audit(path, fixture=False):
    state = dict(hits=0, results=0, flips=0, full=0, multi=0, rects=0,
                 copied_pixels=0, full_pixels=0, draws=0, opaque_rects=0,
                 opaque_pixels=0, device=0, cpu=0, failed=0, bounds_pixels=0,
                 flip_mismatch=0, draw_mismatch=0, malformed=0)
    active = set()
    # The Gallery and the two-region fixture both use a fixed 1080x850
    # workspace. NSH is the only client linked with the flip probe.
    main = None
    for line in path.read_text(errors="replace").splitlines():
        if fixture:
            if re.search(r'P7_REGIONS .*"step": *[1-9]',line):
                state["hits"] += 1
        else:
            if "NSH_HIT " in line:
                state["hits"] += 1
            if state["hits"] and "NSH_RESULT " in line:
                state["results"] += 1
        for tag, count in (("P7_FLIP ", 6), ("P7_DRAW ", 10)):
            if tag not in line:
                continue
            fields = line.split(tag, 1)[1].split()
            if len(fields)!=count or not all(re.fullmatch(r"[0-9]+", f) for f in fields):
                state["malformed"] += 1
                continue
            args = list(map(int, fields))
            if tag == "P7_FLIP ":
                ws, version, n, pixels, size, bad = args
                state["flip_mismatch"] += bad
                if not 0 < pixels <= size or n>16 or (not n and pixels!=size):
                    state["malformed"] += 1
                if main is None and size == 1080*850:
                    main = ws
                if not state["hits"] or ws != main:
                    continue
                active.add(ws)
                state["flips"] += 1
                state["full"] += int(n==0)
                state["multi"] += int(n>1)
                state["rects"] += n
                state["copied_pixels"] += pixels
                state["full_pixels"] += size
            else:
                ws, w, h, n, pixels, device, cpu, failed, bad, bounds = args
                state["draw_mismatch"] += bad
                if ws not in active:
                    continue
                state["draws"] += 1
                state["opaque_rects"] += n
                state["opaque_pixels"] += pixels
                state["device"] += device
                state["cpu"] += cpu
                state["failed"] += failed
                state["bounds_pixels"] += bounds
    if fixture:
        result = path.with_name("regions.json")
        if result.exists():
            records = json.loads(result.read_text())
            state["results"] = len(records)
    state["workspace_id"] = main
    state["copied_per_flip"] = round(state["copied_pixels"]/state["flips"],2) if state["flips"] else None
    state["copy_pct"] = round(100*state["copied_pixels"]/state["full_pixels"],2) if state["full_pixels"] else None
    return state


def report(root):
    sides = ("before", "after")
    rows = []
    data = {}
    for side in sides:
        files = {re.sub(r"^\d+-","",p.stem):p for p in (root/side/"trace").glob("*.log")}
        fixture = root/side/"regions/serial.log"
        if fixture.exists():
            files["regions"] = fixture
        for name, path in files.items():
            data.setdefault(name,{})[side] = audit(path,path==fixture)
    if not data:
        raise ValueError("No damage traces")
    errors = []
    for name,pair in sorted(data.items()):
        valid = all(s in pair and pair[s]["hits"] and pair[s]["flips"] and pair[s]["draws"]
                    and pair[s]["results"] for s in sides)
        comparable = valid and all(pair["before"][k]==pair["after"][k] for k in ("hits","flips","draws","full_pixels"))
        for side in sides:
            if side not in pair:
                continue
            r = pair[side]
            rows.append(dict(name=name,side=side,paired=valid,same_volume=comparable,**r))
            if any(r[k] for k in ("malformed","flip_mismatch","draw_mismatch")):
                errors.append((name,side))
    with (root/"damage.csv").open("w",encoding="utf-8-sig",newline="") as out:
        writer=csv.DictWriter(out,fieldnames=rows[0].keys())
        writer.writeheader()
        writer.writerows(rows)
    print("Damage traces",len(rows),"paired scenes",sum(r["paired"] for r in rows)//2)
    if errors:
        raise ValueError(f"Damage mismatch or malformed probe: {errors}")
    if not any(r["paired"] for r in rows):
        raise ValueError("No paired scenes with both flip and draw coverage")
    return rows


if __name__ == "__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root",type=Path)
    report(parser.parse_args().root)
