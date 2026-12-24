"""Combine P4 layout records and P5 Render timings from paired QEMU runs.

Usage: python3 porting.qemu/report_nsh_p5.py PATH [--p6 | --p7 | --p8 | --p9]
For P6, generate scheduler.csv, display.csv and stages.csv before this report.
PATH/{before,after} must contain pages/pages.jsonl, pages/*.log, xp.log
and xp/serial.log. Optional repeat/{Tree,Scroll}.jsonl come from
test_nsh_p5_repeat.py. The regular P4 reports are regenerated first.
"""
import argparse
from html import escape
import json
from pathlib import Path
import re

import report_nsh_layout as p4
import report_nsh_layout_html as html

STAGES = ("visit", "selectors", "layout", "paint", "submit", "render")
PHASES = {"startup": "启动期", "interaction": "交互期", "result": "结果帧"}
RENDER = re.compile(r"NSH_RENDER\s+" + r"\s+".join([r"(\d+)"] * 8) + r"\s*$")


def collect(path, name):
    """Match by log order and exact (seq, layout_ns), including NSH_RESULT
    between the layout and render stamps. Never promote the previous frame
    when the result frame's trailing Render record is missing.
    """
    samples = {phase: [] for phase in PHASES}
    warnings = []
    xp = name == "xprocs"
    if not path.is_file():
        return samples, "missing log"
    pending = None
    hit = result = False
    last_id = -1
    for lineno, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
        if not xp:
            if "NSH_HIT " in line:
                hit = True
            if hit and "NSH_RESULT " in line:
                result = True
                if pending is None:
                    break
        if "NSH_LAYOUT " in line:
            if result:
                break
            match = p4.PATTERN.search(line)
            pending = None
            if not match:
                warnings.append(f"malformed layout at {lineno}")
                continue
            data = dict(zip(p4.FIELDS, map(int, match.groups())))
            phase = "interaction" if (data["seq"] > 0 if xp else hit) else "startup"
            pending = dict(line=lineno, seq=data["seq"], frame=None, layout_ns=data["ns"],
                           rejected=data["rejected"], render_ns=None)
            samples[phase].append(pending)
        if "NSH_RENDER " not in line:
            continue
        match = RENDER.search(line)
        if not match or pending is None:
            warnings.append(f"invalid or unpaired render at {lineno}")
        else:
            seq, frame, *times = map(int, match.groups())
            if ((seq, times[2]) != (pending["seq"], pending["layout_ns"]) or
                    sum(times[:-1]) > times[-1] or frame <= last_id or not times[-1]):
                warnings.append(f"mismatched render at {lineno}")
            else:
                pending.update({key+"_ns": t for key, t in zip(STAGES, times)})
                pending["frame"] = frame
                last_id = frame
        pending = None
        if result:
            break
    if not xp:
        if not result or name == "Sound":
            samples["interaction"].clear()
        samples["result"] = samples["interaction"][-1:]
    for phase in ("startup", "interaction"):
        missing = sum(f["frame"] is None for f in samples[phase])
        if missing:
            warnings.append(f"{phase} missing {missing} render records")
    return samples, " | ".join(warnings)


def stats(samples):
    values = {}
    for key in STAGES:
        times = [s[key+"_ns"] for s in samples if s.get(key+"_ns") is not None]
        if key in ("layout", "render"):
            values[key+"_n"] = len(times)
            values[key+"_p50_us"] = p4.nearest(times, 50)/1000 if times else None
            values[key+"_max_us"] = max(times)/1000 if times else None
            limit = 1500 if key == "layout" else 5000
            values[f"{key}_over{limit}us"] = sum(t > limit*1000 for t in times) if times else None
        values[key+"_p95_us"] = p4.nearest(times, 95)/1000 if times else None
    # Encoding may move across the paint/submit boundary. Pair by frame
    # before computing either percentile, excluding incomplete records.
    combined = [s["paint_ns"] + s["submit_ns"] for s in samples
                if s.get("paint_ns") is not None and s.get("submit_ns") is not None]
    for rank in (50, 95):
        values[f"paint_submit_p{rank}_us"] = p4.nearest(combined, rank)/1000 if combined else None
    return values


def repeat(folder, page):
    path = folder/"repeat"/(page+".jsonl")
    if not path.exists():
        return []
    records = [json.loads(line) for line in path.read_text().splitlines()]
    if len(records) < 20 or len(records) % 2:
        raise ValueError(f"{path}: incomplete repeat run")
    last = -1
    for step, r in enumerate(records, 1):
        if (r["step"] != step or r["page"] != page or r["frame"] <= last
                or r["state"]["active"] != bool(step % 2)
                or r["hit"]["kind"] != "press" or r["hit"]["events"] != 1):
            raise ValueError(f"{path}: unexpected state at step {step}")
        last = r["frame"]
    return records


def report(root, *, p6=False, p7=False, p8=False, p9=False):
    prefix = "p9" if p9 else "p8" if p8 else "p7" if p7 else "p6" if p6 else "p5"
    p4.report(root)
    html.report(root)
    pages = html.read(root/"layout.csv")
    details, totals = [], []
    for side in p4.SIDES:
        folder = root/side
        paths = {p.stem[3:]: p for p in (folder/"pages").glob("*.log")}
        paths["xprocs"] = folder/"xp"/"serial.log"
        groups = {("Gallery", phase): [] for phase in PHASES}
        groups.update({("xprocs", phase): [] for phase in ("startup", "interaction")})
        for row in pages:
            name = row["name"]
            samples, warning = collect(paths.get(name, folder/"missing"), name)
            row[side+"_render_warning"] = warning
            if warning:
                print(side, name, warning)
            for phase, frames in samples.items():
                key = f"{side}_{phase}_"
                if len(frames) != int(row[key+"n"]):
                    raise ValueError(f"{name} {key} P4/P5 layout sample counts differ")
                row.update({key+k: v for k, v in stats(frames).items()})
                if frames and row[side+"_passed"] == "True":
                    groups["xprocs" if name == "xprocs" else "Gallery", phase].append(frames)
                if phase != "result":
                    for f in frames:
                        record = dict(side=side, name=name, phase=phase, line=f["line"],
                                      frame=f["frame"], seq=f["seq"], rejected=f["rejected"])
                        record.update({s+"_ns": f.get(s+"_ns") for s in STAGES})
                        if p9:
                            record["paint_submit_ns"] = (f["paint_ns"] + f["submit_ns"]
                                                         if f.get("frame") is not None else None)
                        details.append(record)
        for page in ("Tree", "Scroll"):
            data = repeat(folder, page)
            if data:
                groups[page, "repeat"] = [data]
                groups[page, "activate"] = [data[::2]]
                groups[page, "restore"] = [data[1::2]]
        for (app, phase), series in groups.items():
            pooled = [item for frames in series for item in frames]
            values = stats(pooled)
            totals.append(dict(side=side, app=app, phase=phase, pages=len(series), **values))
            print(side, app, phase, "layout P95/max us", values["layout_p95_us"],
                  values["layout_max_us"], "Render P95/max us", values["render_p95_us"],
                  values["render_max_us"], "n", values["render_n"])
    p4.emit(root/f"{prefix}.csv", pages)
    p4.emit(root/f"{prefix}-summary.csv", totals)
    if details:
        p4.emit(root/f"{prefix}-frames.csv", details)
    render_html(root, pages, totals, prefix=prefix)


def pair(before, after):
    return f"{html.ms(before)} → <b>{html.ms(after)}</b>"


def summary_table(totals, combined=False):
    heads = ("场景", "样本数", "布局 P95", "布局最大值", "Render P95", "Render 最大值")
    metrics = ("layout_p95_us", "layout_max_us", "render_p95_us", "render_max_us")
    if combined:
        heads += ("绘制准备与提交 P50", "绘制准备与提交 P95")
        metrics += ("paint_submit_p50_us", "paint_submit_p95_us")
    titles = dict(PHASES, repeat="连续交互", activate="展开 / 放大", restore="折叠 / 恢复")
    groups = {}
    for entry in totals:
        groups.setdefault((entry["app"], entry["phase"]), {})[entry["side"]] = entry
    rows = []
    for (app, phase), series in groups.items():
        name = "跨页结果帧" if phase == "result" else titles[phase]
        counts = " → ".join(str(series.get(s, {}).get("render_n", "—")) for s in p4.SIDES)
        cells = [f"{app} · {name}", counts]
        for metric in metrics:
            values = [series.get(side, {}).get(metric) for side in p4.SIDES]
            cells.append(pair(*values))
        rows.append("<tr>"+"".join(f"<td>{c}</td>" for c in cells)+"</tr>")
    return ('<div class="table"><table><thead><tr>'+"".join(f"<th>{h}</th>" for h in heads)
            +"</tr></thead><tbody>"+"".join(rows)+"</tbody></table></div>")


def page_row(root, row):
    xp = row["name"] == "xprocs"
    name = escape(row["name"])
    title = "进程排序、搜索及历史" if xp else escape(html.action(row, "after"))
    ok = [row[s+"_passed"] == "True" for s in p4.SIDES]
    status = " → ".join("通过" if v else "失败" for v in ok)
    cells = []
    flags = [] if all(ok) else ["failed"]
    order = [row["name"]]
    for phase in ("interaction", "result", "startup"):
        for metric in ("layout", "render"):
            for percentile in (("max",) if phase == "result" else ("p95", "max")):
                key = f"_{phase}_{metric}_{percentile}_us"
                values = [row[s+key] for s in p4.SIDES]
                before, after = values
                tone = ""
                if phase == "interaction" and percentile == "max":
                    if None in values:
                        flags.append("missing")
                    if after and after > (1500 if metric == "layout" else 5000):
                        flags.append(metric)
                        tone = "bad"
                if phase == "interaction" and metric == "render" and percentile == "p95":
                    if before and after and after > before:
                        flags.append("slower")
                cells.append(f'<td class="{tone}">{pair(*values)}</td>')
                order.append(after)
    bodies = []
    for side in p4.SIDES:
        issue = escape(row[side+"_render_warning"])
        bodies.append(f"<div>{html.panel(root,row,side)}<p>{issue}</p></div>")
    count = " → ".join(str(row[s+"_interaction_render_n"]) for s in p4.SIDES)
    sort = escape(json.dumps(order, ensure_ascii=False))
    return f"""<tbody data-flags="{' '.join(flags)}" data-sort="{sort}"><tr>
    <td><button class="open" aria-expanded="false">{name}</button><small>{title}</small></td>
    <td class="{'good' if all(ok) else 'bad'}">{status}</td><td>{count}</td>
    {''.join(cells)}</tr><tr hidden><td colspan="13"><div class="panels">{''.join(bodies)}</div>
    </td></tr></tbody>"""


def scheduler_panel(root):
    sources = [(root/"scheduler.csv", "回调统计"), (root/"display.csv", "显示对照")]
    for side in p4.SIDES:
        for folder, cases in (("scheduler", (("single", "单窗口"), ("multi", "独立窗口"))),
                              ("shared", (("batch", "批量更新"), ("shared", "共享信号")))):
            for case, title in cases:
                for ext, label in (("json", "记录"), ("log", "日志")):
                    sources.append((root/side/folder/(case+"."+ext), html.LABEL[side]+" "+title+label))
    return f"""<h2>帧调度与多窗口</h2>
    <p>独立窗口检查无关重绘。共享信号测试在一次点击中写入八次，检查两个窗口能否各自显示最终值。调度埋点包括串口开销，回调结束时间不代表屏幕呈现时间。</p>
    <div class="links">{html.links(root, sources)}</div>"""


def command_panel(root, direct=False):
    records = []
    for line in (root/"after/pages/pages.jsonl").read_text().splitlines():
        page = json.loads(line)
        r = page.get("redraw") or {}
        records.append(dict(name=page["name"], phase="redraw", batches=int("submitted" in r),
                            submitted=r.get("submitted"), frames=r.get("commands"), rows=r.get("commandRows"),
                            fields=r.get("commandFields"), bytes=r.get("commandBytes"), refs=r.get("commandRefs")))
        if direct:
            records[-1].update(direct=r.get("direct"), directRows=r.get("commandRows") if r.get("direct") else None,
                               snapshots=None, scratchGrows=r.get("scratchGrows"), slotGrows=r.get("slotGrows"),
                               scratchBytes=None)
    hits = sum(r["frames"] == 1 for r in records)
    logs = sorted((root/"after").glob("stage*/*-batch-only.log"))
    for log in logs:
        text = log.read_text(errors="replace")
        def counts(marker):
            line = next((v for v in text.splitlines() if marker in v), "")
            return {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)", line)}
        batch, cmd = counts("BENCH_NATIVE "), counts("BENCH_COMMANDS ")
        records.append(dict(name=log.name.split("-")[0], phase=log.parent.name,
                            batches=batch.get("batch"), submitted=batch.get("submitted"),
                            **{k: cmd.get(k) for k in ("frames", "rows", "fields", "bytes", "refs")}))
        if direct:
            d = counts("BENCH_DIRECT ")
            records[-1].update(direct=d.get("frames"), directRows=d.get("rows"),
                               **{k: d.get(k) for k in ("snapshots", "scratchGrows", "slotGrows", "scratchBytes")})
    p4.emit(root/"commands.csv", records)
    links = html.links(root, [(root/"commands.csv", "原生提交计数")] +
                       [(path, path.parent.name+" "+path.stem) for path in logs])
    return f"""<h2>二进制命令提交</h2>
    <p>Gallery 结果重绘帧有 {hits} / {len(records)-len(logs)} 页记录到二进制提交。
    连续交互统计取自计时区间前后的原生计数差。bytes 仅计命令缓冲使用量，另列 JS 引用数量。
    空值表示无计数记录。</p><div class="links">{links}</div>"""


def render_html(root, pages, totals, prefix="p5"):
    scheduler = scheduler_panel(root) if prefix == "p6" else ""
    title = "P6 帧调度、布局与 Render 性能" if prefix == "p6" else "布局与 Render 性能"
    if prefix == "p9":
        title = "P9 直接写入与原生暂存复用"
        scheduler = command_panel(root, direct=True) + (
            "<p>绘制准备与提交按同帧求和后统计。direct 为直接提交帧数，snapshots 为计时区间内按需快照数。"
            "scratchGrows、slotGrows 仅统计命令暂存与持久槽扩容，scratchBytes 为区间结束时暂存容量。</p>")
    if prefix == "p8":
        title = "P8 二进制命令、布局与 Render 性能"
        scheduler = command_panel(root)
    if prefix == "p7":
        title = "P7 局部刷新、布局与 Render 性能"
        sources = [(root/"damage.csv", "损伤与像素校验"), (root/"display.csv","显示对照")]
        for side in p4.SIDES:
            sources.append((root/side/"regions/serial.log", html.LABEL[side]+" 双区域日志"))
            sources.extend((p, html.LABEL[side]+" "+p.stem) for p in sorted((root/side/"trace").glob("*.log")))
        scheduler = f"""<h2>损伤区域与缓冲交接</h2>
        <p>从首次命中或双区域更新至日志结束，包含自主动画。按工作区统计发布及后续绘制，不能按帧一一对应。same_volume 表示操作、发布与绘制数量及总画布像素相同。错误检查包括启动，局部合成比对仅覆盖可见的不透明区域。计时另用无像素探针构建。</p>
        <div class="links">{html.links(root,sources)}</div>"""
    links = html.links(root, [(root/f, title) for f, title in (
        ("index.html", "布局对照与截图"), (f"{prefix}.csv", "逐项 CSV"),
        (f"{prefix}-summary.csv", "汇总 CSV"), (f"{prefix}-frames.csv", "原始帧"),
        ("stages.csv", "批量基准"))] +
        [(root/side/"repeat"/(app+".jsonl"), html.LABEL[side]+" "+app+" 连续交互")
         for app in ("Tree", "Scroll") for side in p4.SIDES])
    labels = ["交互布局 P95", "交互布局最大", "交互 Render P95", "交互 Render 最大",
              "结果帧布局", "结果帧 Render", "启动布局 P95", "启动布局最大",
              "启动 Render P95", "启动 Render 最大"]
    heads = "".join(f'<th><button data-key="{i}">{t}</button></th>'
                    for i, t in enumerate(labels, 1))
    passed = " → ".join(str(sum(p[s+"_passed"] == "True" for p in pages)) for s in p4.SIDES)
    cards = []
    for app, phase, label in (("Gallery", "result", "Gallery 跨页结果帧"),
                              ("Gallery", "interaction", "Gallery 全部交互帧"),
                              ("xprocs", "interaction", "xprocs 运行期")):
        group = [r for r in totals if r["app"] == app and r["phase"] == phase]
        values = [v["render_p95_us"] for v in group]
        layout = [v["layout_p95_us"] for v in group]
        cards.append(f"""<article><h3>{label}</h3>
        <div class="score">{pair(*values)} {html.delta(*values)}</div>
        <small>布局 P95　{pair(*layout)}　{html.delta(*layout)}</small></article>""")
    issues = [p for p in pages if any(p[s+"_render_warning"] for s in p4.SIDES)]
    warning = f'<p class="bad">{len(issues)} 项存在计时异常，请展开核查。汇总样本数按 Render 计。</p>' if issues else ""
    page = f"""<!doctype html><html lang="zh-CN"><meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>NSH {title} · EwokOS</title>
    <style>{html.STYLE}
    .panels{{max-width:1070px}}.cards{{grid-template-columns:repeat(auto-fit,minmax(280px,1fr))}}
    .table td:first-child,.table th:first-child{{position:sticky;left:0;background:#f8faff}}
    .table th:first-child{{z-index:2}}.table td[colspan]{{white-space:normal}}
    .table td small{{max-width:180px}}.table td{{padding:13px 15px}}
    .table td[colspan] small{{max-width:none}}.table{{max-height:82vh}}
    </style><main><header><span>EWOKOS　/　NSH　/　{prefix.upper()}</span>
    <span>QEMU　·　优化前 → 优化后　·　毫秒</span></header>
    <h1>{title}对照</h1>
    <p>官方 Gallery 与 xprocs　·　交互通过数 <b>{passed}</b> / 76</p>
    <div class="links">{links}</div>{scheduler}
    <h2>Render P95</h2><div class="cards">{''.join(cards)}</div>{warning}
    <h2>分场景对照</h2><p>每个时段独立统计。连续操作如有记录，另列启动后的展开与恢复样本。</p>
    {summary_table(totals, prefix=="p9")}
    <h2>交互核查</h2>
    <p>点击名称查看命中、观察结果、日志和截图。表头按优化后耗时排序，横向滚动可查结果帧与启动耗时。帧数列为交互期 Render 样本数。</p>
    <div class="tools"><input type="search" aria-label="搜索" placeholder="查找示例或交互结果">
    <select aria-label="筛选"><option value="">全部记录</option>
    <option value="layout">优化后交互布局最大值 &gt; 1.5 ms</option>
    <option value="render">优化后交互 Render 最大值 &gt; 5 ms</option>
    <option value="slower">交互 Render P95 增加</option>
    <option value="missing">交互计时缺失</option><option value="failed">交互失败</option>
    </select><output aria-live="polite">76 项</output></div>
    <div class="table"><table id="pages"><thead><tr><th><button data-key="0">示例</button></th>
    <th>验证结果</th><th>帧数</th>{heads}</tr></thead>{''.join(page_row(root,p) for p in pages)}</table></div>
    <footer><h2>计时口径</h2>
    <p>Render 从 render 入口到 flushDerived 完成，扣除 NSH_LAYOUT 打印、标签日志和 inspectGalleryFrame 等观察区间。包括测试内 nativeXwinBatch 包装与原生提交，未覆盖屏幕呈现时间。跳过布局的纯时钟更新不在本表内。</p>
    <p>visit 含组件访问与局部重放，selectors 含选择器和焦点处理，布局含首次计算、文本回流与二次计算，paint 至 Widget++ 提交前，submit 包含提交和其后绘制。Render 另含准备和清理，各项分位数不可相加。</p>
    <p>Gallery 以首次 NSH_HIT 分隔启动与交互，交互截至首次 NSH_RESULT。依据输入序号及布局纳秒值配对其后的 Render。跨页结果帧每页只取窗口内最后一帧。xprocs 按 seq = 0 和 seq &gt; 0 分为启动与运行阶段，含定时刷新。</p>
    <p>分位数取升序第 ⌈N × 百分比⌉ 项。单帧的 P95 等于该次样本，无法说明长期分布。— 表示未测或不适用，含 Sound 的音频交互。逐项数据保留失败记录，汇总仅取通过项。</p></footer>
    </main><script>{html.SCRIPT.replace("querySelector('table')", "querySelector('#pages')")}</script></html>"""
    (root/f"{prefix}.html").write_text(page, encoding="utf-8")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--p9", action="store_true", help="Emit p9.* with direct and scratch counters")
    mode.add_argument("--p8", action="store_true", help="Emit p8.* with command counters")
    mode.add_argument("--p7", action="store_true", help="Emit p7.* with damage evidence")
    mode.add_argument("--p6", action="store_true", help="Emit p6.* with frame scheduler evidence")
    args = parser.parse_args()
    report(args.root, p6=args.p6, p7=args.p7, p8=args.p8, p9=args.p9)
