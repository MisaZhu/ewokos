"""Generate an offline Chinese NSH layout report from report_nsh_layout.py output."""
import argparse
import csv
from html import escape
import json
from pathlib import Path
from urllib.parse import quote

SIDES = ("before", "after")
LABEL = {"before": "优化前", "after": "优化后"}
GROUPS = (("gallery", "result", "Gallery · 跨页结果帧"),
          ("gallery", "interaction", "Gallery · 全部交互帧"),
          ("xprocs", "interaction", "xprocs · 运行期"),
          ("gallery", "startup", "Gallery · 启动期"),
          ("xprocs", "startup", "xprocs · 启动期"))


def read(path):
    with path.open(encoding="utf-8-sig", newline="") as stream:
        return list(csv.DictReader(stream))


def number(value):
    return float(value) if value else None


def ms(value):
    if value is None:
        return "—"
    result = f"{value/1000:.3f}"
    return "&lt;0.001" if value and result == "0.000" else result


def delta(a, b):
    if not a or b is None:
        return "—"
    pct = 100*(b-a)/a
    tone = "good" if pct < 0 else "bad" if pct > 0 else ""
    return f'<span class="{tone}">{pct:+.1f}%</span>' if pct else "0%"


def links(root, paths):
    return " ".join(f'<a href="{quote(p.relative_to(root).as_posix())}">{escape(text)}</a>'
                    for p, text in paths if p.is_file())


def evidence(root, side, name):
    base = root/side
    if name == "xprocs":
        items = [(base/"xp.log", "交互日志"), (base/"xp"/"serial.log", "串口")]
        items.extend((p, p.stem) for p in sorted((base/"xp").glob("*.png")))
    else:
        items = []
        for p in sorted((base/"pages").glob("*.log")):
            if p.stem[3:] == name:
                items = [(p.with_suffix(".before.png"), "操作前"),
                         (p.with_suffix(".png"), "操作后"), (p, "串口")]
                break
    return links(root, items) or "暂无附件"


def action(row, side):
    data = json.loads(row[side+"_action"] or "null")
    if isinstance(data, list):
        return " › ".join(data)
    if not data:
        return "—"
    return " · ".join(str(data[k]) for k in ("target", "keys") if data.get(k))


def panel(root, row, side):
    hits = json.loads(row[side+"_hits"] or "null") or []
    events = " · ".join(f'{h.get("kind", "")} {h.get("control", "")} ×{h.get("events", 1)}'
                        for h in hits)
    observed = escape(row[side+"_observed"]) or "—"
    warn = escape(row[side+"_warning"])
    n = row[side+"_interaction_n"]
    peak = ms(number(row[side+"_interaction_max_us"]))
    return f"""<section><b>{LABEL[side]}</b> · {n} 帧 · 最长 {peak} ms
    <p>操作　{escape(action(row, side))}</p><p>命中　{escape(events) or "—"}</p>
    <p>观察　{observed}</p><p class="bad">{warn}</p>
    <div class="links">{evidence(root, side, row['name'])}</div></section>"""


def render_row(root, row):
    xp = row["name"] == "xprocs"
    key = "_interaction_p95_us" if xp else "_result_max_us"
    a, b = [number(row[s+key]) for s in SIDES]
    pct = 100*(b-a)/a if a and b is not None else None
    status = ["通过" if row[s+"_passed"] == "True" else "未通过" for s in SIDES]
    equal = {"True": "一致", "False": "有差异", "": "未比对"}
    checks = [equal[row[key]] for key in ("before_sha256_equal", "sha256_equal")]
    flags = []
    if b is not None and b > 1500:
        flags.append("over")
    if int(row["after_interaction_over1500us"] or 0):
        flags.append("peak")
    if pct and pct > 0:
        flags.append("slower")
    if "未通过" in status:
        flags.append("fail")
    if None in (a, b):
        flags.append("missing")
    if "有差异" in checks:
        flags.append("changed")
    preview = "进程检索、排序与历史" if xp else action(row, "after")
    name = escape(row["name"])
    values = [row["name"], a, b, pct, int(row["after_hit_count"])]
    sort = escape(json.dumps(values, ensure_ascii=False))
    detail = "".join(panel(root, row, s) for s in SIDES)
    return f"""<tbody data-flags="{' '.join(flags)}" data-sort="{sort}">
    <tr><td><button class="open" aria-expanded="false">{name}</button>
    <small>{escape(preview)}</small></td>
    <td class="{'bad' if 'fail' in flags else 'good'}">{' → '.join(status)}</td>
    <td>{'运行 P95' if xp else '结果帧'}</td>
    <td>{ms(a)}</td><td class="{'bad' if 'over' in flags else ''}"><b>{ms(b)}</b></td>
    <td>{delta(a,b)}</td><td>{row['before_hit_count']} → {row['after_hit_count']}</td></tr>
    <tr hidden><td colspan="7"><div class="panels">{detail}</div>
    <small>操作前截图 SHA-256 {checks[0]}　·　操作后截图 SHA-256 {checks[1]}</small>
    </td></tr></tbody>"""


def cards(summary):
    out = []
    for app, phase, label in GROUPS:
        rows = [summary[side, app, phase] for side in SIDES]
        a, b = [number(r["p95_us"]) for r in rows]
        scale = max(a or 0, b or 0, 1800)*1.1
        bars = []
        for r, value in zip(rows, (a, b)):
            bars.append(f"""<div class="bar"><span>{LABEL[r['side']]}</span>
            <div style="--target:{150000/scale:.3f}%"><i style="width:{100*(value or 0)/scale:.3f}%"></i></div>
            <b>{ms(value)}</b></div>""")
        out.append(f"""<article><h3>{label}</h3>
        <div class="score">{ms(b)} <small>ms</small> {delta(a,b)}</div>
        {''.join(bars)}<small>样本 {rows[0]['n']} → {rows[1]['n']}　·　超标 {rows[0]['over1500us'] or '—'} → {rows[1]['over1500us'] or '—'}</small>
        </article>""")
    return "".join(out)


def report(root):
    rows = read(root/"layout.csv")
    summary = {(r["side"], r["app"], r["phase"]): r for r in read(root/"layout-summary.csv")}
    if len(rows) != 76 or len({r["name"] for r in rows} | {"xprocs"}) != 76:
        raise ValueError("Expected 75 Gallery pages and xprocs")
    passed = [sum(r[s+"_passed"] == "True" for r in rows) for s in SIDES]
    download = links(root, [(root/f, label) for f, label in (
        ("layout.csv","逐项 CSV"), ("layout-summary.csv","汇总 CSV"),
        ("layout-frames.csv","原始帧"), ("stages.csv","批量基准"),
        ("before/xp.log","xprocs 优化前日志"), ("after/xp.log","xprocs 优化后日志"))])
    body = "".join(render_row(root, r) for r in rows)
    page = f"""<!doctype html><html lang="zh-CN"><meta charset="utf-8">
    <meta name="viewport" content="width=device-width, initial-scale=1">
    <title>NSH 布局性能对照 · EwokOS</title><style>{STYLE}</style>
    <main><header><span>EWOKOS　/　NSH　/　P4</span><span>QEMU　·　布局目标 P95 ≤ 1.5 ms</span></header>
    <h1>增量布局性能对照</h1>
    <p>官方 Gallery 75 项与 xprocs　·　交互通过数 <b>{passed[0]} → {passed[1]}</b> / 76</p>
    <h2>布局耗时 P95</h2><p>虚线表示 1.5 ms。每张图独立缩放，变化率按优化前耗时计算。</p>
    <div class="cards">{cards(summary)}</div>
    <h2>逐项交互记录</h2><p>点击名称查看两版命中控件、结果与截图。Gallery 每项仅取一次结果帧，xprocs 显示运行期 P95。耗时单位为 ms。</p>
    <div class="tools"><input type="search" aria-label="搜索" placeholder="搜索示例、操作、控件或结果">
    <select aria-label="筛选"><option value="">全部记录</option>
    <option value="over">优化后表中耗时 &gt; 1.5 ms</option>
    <option value="peak">优化后任一交互帧超标</option>
    <option value="slower">耗时增加</option><option value="fail">交互未通过</option>
    <option value="missing">缺少计时</option><option value="changed">截图有差异</option></select>
    <output aria-live="polite">76 项</output></div>
    <div class="table"><table><thead><tr>
    <th><button data-key="0">示例</button></th><th>验证结果</th><th>计时口径</th>
    <th><button data-key="1">优化前</button></th><th><button data-key="2">优化后</button></th>
    <th><button data-key="3">变化</button></th><th><button data-key="4">命中次数</button></th></tr></thead>
    {body}</table></div>
    <footer><h2>如何阅读这些数字</h2>
    <p>耗时覆盖布局与回流。显示帧率、输入到屏幕的延迟和完整渲染耗时需单独测量。P95 取升序样本第 ⌈0.95 × N⌉ 项，超标数按未舍入的原始值统计。</p>
    <p>Gallery 启动期截至首个 NSH_HIT。交互期从该标记到随后首个 NSH_RESULT，最后一个布局样本作为当页结果帧。跨页 P95 汇总每页一个结果帧，全部交互帧 P95 汇总窗口内每一帧。</p>
    <p>xprocs 按 seq = 0 和 seq &gt; 0 分为启动与运行期，运行期包含定时刷新。缺失样本用 — 标记，Sound 不计交互布局。截图哈希比较同一操作阶段的两版图像，交互通过情况另列。</p>
    <div class="links">{download}</div></footer></main>
    <script>{SCRIPT}</script></html>"""
    (root/"index.html").write_text(page, encoding="utf-8")


STYLE = """
*{box-sizing:border-box}body{margin:0;background:#f4f6fa;color:#192842;font:15px/1.6 system-ui,sans-serif;font-variant-numeric:tabular-nums}
main{width:min(94%,1220px);margin:32px auto 60px}header,.tools,.links{display:flex;align-items:center;gap:12px;flex-wrap:wrap}
header{justify-content:space-between;font-size:13px;font-weight:650;color:#38578e;border-bottom:1px solid #d5dce8;padding:12px 0}
h1{font-size:clamp(28px,5vw,46px);margin:30px 0 0;letter-spacing:-.03em}h2{margin:36px 0 0;font-size:22px}
p{margin:6px 0;color:#526078}small{display:block;color:#586b84;font-size:13px}
.cards{display:grid;grid-template-columns:repeat(auto-fit,minmax(210px,1fr));gap:10px;margin-top:18px}
article,.table,footer{background:white;border:1px solid #e0e6f0;border-radius:16px}
article{padding:18px}h3{margin:0;font-size:15px}.score{font-size:26px;font-weight:650;margin:6px 0 16px}
.score small,.score span{display:inline;font-size:13px;font-weight:500}.score span{float:right;margin-top:11px}
.bar{display:grid;align-items:center;grid-template-columns:40px 1fr 50px;gap:5px;font-size:12px;color:#53617b;margin:5px 0}
.bar b{text-align:right}.bar div{height:8px;background:#edf1f8;position:relative;border-radius:5px}
.bar div:after{content:"";position:absolute;left:var(--target);top:-4px;height:16px;border-left:1px dashed #9f5039}
i{display:block;height:100%;border-radius:5px;background:#91a5bf}.bar+.bar i{background:#355fdb}article>small{margin-top:14px}
.tools{margin:20px 0 12px}.tools input{flex:1;min-width:215px}input,select{background:white;border:1px solid #c8d2e1;padding:10px 12px;border-radius:10px;color:inherit;font:inherit}
.table{overflow:auto;max-height:76vh}table{width:100%;border-collapse:separate;border-spacing:0;font-size:14px}
th,td{text-align:right;white-space:nowrap;padding:14px;border-bottom:1px solid #e6ebf2}th:first-child,td:first-child{text-align:left}
th{position:sticky;top:0;background:#e8eef8;z-index:1}button{background:none;border:0;padding:0;cursor:pointer;font:inherit;color:inherit;font-weight:650}
th button:after{content:" ↕"}[aria-sort=ascending] button:after{content:" ↑"}[aria-sort=descending] button:after{content:" ↓"}
.open,a{color:#254fc1}.open:before{content:"＋ ";color:#7283a2}.open[aria-expanded=true]:before{content:"− "}
td small{max-width:320px;white-space:normal;overflow-wrap:anywhere}tbody:hover{background:#f8faff}
.good{color:#087653}.bad{color:#bd3c22}.panels{display:grid;grid-template-columns:1fr 1fr;gap:20px;white-space:normal;overflow-wrap:anywhere;margin-bottom:12px}
.panels section{min-width:0;background:#f1f5fb;padding:16px;border-radius:12px}.links{gap:6px 12px;margin-top:8px}a{text-underline-offset:3px}
footer{padding:24px;margin-top:20px}footer h2{margin:0 0 10px}footer .links{margin-top:20px}
@media(max-width:700px){.panels{grid-template-columns:1fr;width:80vw}td,th{padding:10px}td small{max-width:165px}}
"""


SCRIPT = """
const table=document.querySelector('table'), rows=Array.from(table.tBodies);
const search=document.querySelector('input'), filter=document.querySelector('select');
const entries=rows.map(el=>({el, keys:JSON.parse(el.dataset.sort),
  flags:el.dataset.flags.split(' '), text:el.textContent.toLowerCase()}));
function update(){
  const q=search.value.trim().toLowerCase();
  let count=0;
  for(const item of entries){
    item.el.hidden=!item.text.includes(q)||(filter.value!==""&&!item.flags.includes(filter.value));
    if(!item.el.hidden) count++;
  }
  document.querySelector('output').textContent=count+' 项';
}
search.oninput=filter.onchange=update;
for(const button of document.querySelectorAll('th button')){
  button.onclick=()=>{
    const k=Number(button.dataset.key), th=button.parentElement;
    const desc=th.getAttribute('aria-sort')==='ascending';
    table.querySelectorAll('th').forEach(cell=>cell.removeAttribute('aria-sort'));
    th.setAttribute('aria-sort',desc?'descending':'ascending');
    entries.sort((a,b)=>{
      const x=a.keys[k], y=b.keys[k];
      if(x===null||y===null) return Number(x===null)-Number(y===null);
      return (desc?-1:1)*(k===0?x.localeCompare(y):x-y);
    });
    for(const entry of entries) table.appendChild(entry.el);
  };
}
for(const button of document.querySelectorAll('.open')){
  button.onclick=()=>{
    const detail=button.closest('tbody').rows[1];
    detail.hidden=!detail.hidden;
    button.setAttribute('aria-expanded',String(!detail.hidden));
  };
}
update();
"""

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    report(parser.parse_args().root)
