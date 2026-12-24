"""Build a self-contained offline comparison from paired ramfb test directories.

python3 porting.qemu/report_nsh_display.py dist/nsh-xwin/p2
The input layout is {before,after}/{pages/pages.jsonl,xp/serial.log} with the
corresponding trace files. Keep screenshots beside the report for drill-down.
"""
import argparse
from html import escape
import json
from pathlib import Path
import statistics
from urllib.parse import quote

from report_nsh_ramfb import metrics


def load(root, side):
    base = root / side
    result = {}

    def links(items):
        return [(label, quote(str(p.relative_to(root)))) for label, p in items
                if p.is_file() and p.resolve().is_relative_to(base.resolve())]

    def record(name, path, action, observed, error, drag_error, pictures):
        if name in result:
            raise ValueError(f"Duplicate entry {name} in {base}")
        pictures += [("串口",path.with_suffix(".log")),("内容时间线",path.with_suffix(".ramfb.json")),
                     ("拖动时间线",path.with_suffix(".drag.json")),("QEMU 表面",path.with_suffix(".surface"))]
        item = result[name] = dict(action=action, observed=observed, error=error,
                                   drag_error=drag_error, links=links(pictures))
        try:
            item.update(metrics(path, action, name=="xprocs"))
        except (OSError, ValueError, KeyError, IndexError, ZeroDivisionError) as exc:
            item["trace_error"] = f"时间线不可用 · {type(exc).__name__}"
        if "drag_fps" not in item and not item["drag_error"]:
            item["drag_error"] = "缺少拖动时间线"

    folder = base / "pages"
    for line in (folder / "pages.jsonl").read_text().splitlines():
        p = json.loads(line)
        path = folder / Path(p.get("image") or "missing.png").name
        error = p.get("error") or ("" if p.get("loaded") and p.get("observed") else "缺少功能响应")
        record(p["name"], path, p.get("action") or {}, p.get("observed"), error,
               p.get("drag",{}).get("error",""), [("操作前",folder / Path(p.get("before") or "missing").name),
               ("操作后",path),("逐页数据",folder/"pages.jsonl")])

    folder = base / "xp"
    path = folder / "serial.log"
    if path.exists():
        run = base / "xp.log"
        status = run.read_text(errors="replace") if run.exists() else ""
        observed = next((s for s in status.splitlines() if s.startswith("XPROCS_OK")), "")
        error = "" if observed else "未找到 XPROCS_OK"
        if "XPROCS_DONE" not in path.read_text(errors="replace"):
            error = "缺少 XPROCS_DONE"
        if not observed:
            observed = "请检查运行日志"
        drag_error = ""
        for line in status.splitlines():
            if line.startswith("DRAG "):
                drag_error = json.loads(line[5:]).get("error", "")
        record("xprocs",path,dict(target="暂停、排序、翻页、滚轮、核筛选、搜索、详情、恢复、历史",
               expected="状态及可逆像素检查均通过"), observed,error,drag_error,
               [("运行日志",run)]+[(p.stem,p) for p in sorted(folder.glob("*.png"))])
    return result


def valid(item, key):
    return (not item.get("error") and not item.get("trace_error") and item.get(key) is not None
            and (not key.startswith("drag_") or not item.get("drag_error")))


def render(root):
    sources = [load(root, side) for side in ("before","after")]
    names = sorted(set(sources[0]) | set(sources[1]),key=lambda n:(n!="xprocs", n.casefold()))
    data = [dict(name=n, runs=[source.get(n,{"error":"缺少此版本"}) for source in sources]) for n in names]
    pages = [row["runs"] for row in data if row["name"]!="xprocs"]

    def card(key,label,unit):
        pairs = [r for r in pages if all(valid(v,key) for v in r)
                 and (key!="first_change_ms" or not any(v["last500ms_pre_changes"] for v in r))]
        nums = [f"{statistics.median(r[i][key] for r in pairs):.2f}" if pairs else "—" for i in range(2)]
        return (f'<article>{escape(label)} <small>{unit}</small><b>{nums[0]} → {nums[1]}</b>'
                f'<small>{len(pairs)} 项配对中位数</small></article>')

    passed = [sum(not pair[i]["error"] for pair in pages) for i in range(2)]
    cards = (f'<article>Gallery 功能通过<b>{passed[0]} → {passed[1]}</b><small>共收录 {len(pages)} / 75 项</small></article>'
             +card("drag_fps","窗口拖动","FPS")+card("drag_publish_fps","前台发布","FPS")
             +card("first_change_ms","静态观察组首变","ms"))
    encoded = json.dumps(data,ensure_ascii=False).replace("<",r"\u003c")
    return TEMPLATE.replace("@CARDS@",cards).replace("@DATA@",encoded)


TEMPLATE = """<!doctype html><html lang="zh-CN"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1"><title>EwokOS · 显示验收</title>
<style>
*{box-sizing:border-box}body{margin:0;color:#152c40;background:#f1f5f8;font:14px/1.6 -apple-system,BlinkMacSystemFont,"PingFang SC",sans-serif;font-variant-numeric:tabular-nums}
main{max-width:1580px;margin:auto;padding:36px 3%}header{background:#092d42;color:#fff;padding:32px;border-radius:20px}
h1{font-size:clamp(24px,3vw,38px);letter-spacing:-1px;margin:6px 0}header p{margin:0;color:#c8e9e8}
header strong{color:#7ae5ce;letter-spacing:2px}section{display:grid;grid-template-columns:repeat(auto-fit,minmax(225px,1fr));gap:12px;margin-top:24px}
article{padding:16px;background:#16445a;border-radius:12px}article b{display:block;font-size:24px}article small{color:#c3e3e5}
details{margin:18px 0;padding:14px 18px;background:#fff;border-radius:12px}summary,button{cursor:pointer}li{margin:6px 0}
nav{display:flex;align-items:center;flex-wrap:wrap;gap:10px;margin:18px 0}input,select,button{color:inherit;font:inherit;border-radius:9px;border:1px solid #cbd9e0;background:white;padding:8px 12px}
input{min-width:220px;flex:1}button:focus-visible,summary:focus-visible{outline:3px solid #26ab97}#count{min-width:62px;text-align:right}
.scroll{overflow:auto;max-height:75vh;border-radius:14px}table{width:100%;border-collapse:separate;border-spacing:0;text-align:right;white-space:nowrap;background:#fff}
th{position:sticky;top:0;background:#e1eaf0;z-index:1;color:#2a526a}td,th{padding:13px 10px;border-bottom:1px solid #e6edf2}
td:first-child,th:first-child{text-align:left;padding-left:18px}td:last-child{padding-right:18px}td button{border:0;padding:0;font-weight:650;background:none;text-align:left}
tr.main:hover{background:#f5fafd}td span{color:#677f91}td i{font-style:normal;font-size:11px;border-radius:5px;padding:2px 5px;margin-left:6px;color:#714209;background:#fff2d9}
td i.bad{color:#931928;background:#ffe9ed}.good{color:#006c5f}.down{color:#a74719}.extra td{white-space:normal;background:#edf6f7}
.pair{display:grid;grid-template-columns:1fr 1fr;gap:28px;max-width:1180px;overflow-wrap:anywhere}.pair p{margin:5px 0}
a{display:inline-block;color:#006677;margin:4px 14px 0 0}small,footer{color:#516d82}footer{margin-top:12px}
@media(max-width:720px){main{padding:12px}header{padding:17px}.pair{grid-template-columns:1fr;width:80vw}}
</style><main><header><strong>EWOKOS　/　QEMU RAMFB</strong><h1>窗口合成与输入响应</h1>
<p>优化前 → 优化后　·　Gallery 与 xprocs　·　统一拖动负载和实际交互分开测量</p><section>@CARDS@</section></header>
<details open><summary>怎样阅读这些结果</summary><ul>
<li>拖动变化 FPS 统计约 2 秒、240 次位移输入期间窗口左缘采样区的画面变化。发布 FPS 统计同期观测到的 ramfb 前台页提交，重复画面也可能计入。两者均不代表物理显示器刷新率。</li>
<li>内容 FPS 按每页自然交互窗口内的像素变化计数，包含静止与等待。静态页面无需持续重画。漏采按发布序号间隙计，表中依次为内容 / 拖动，漏采时变化次数可能偏低。</li>
<li>首变从 QMP 松开、悬停或按键到下个事件前首次观测到内容变化。xprocs 汇总多次松开的中位数。拖动首变包含越过移动阈值的时间。时延含主机轮询开销。</li>
<li>任一版本操作前 500 ms 检测到变化，标为“自动变化”，不纳入顶部首变中位数。鼠标指针、定时器或动画都可能影响像素，时间顺序不能证明输入因果。“—”表示无可测响应或数据缺失。功能检查与像素采样独立。</li>
</ul></details>
<nav><input id="query" type="search" aria-label="搜索" placeholder="按名称、动作或预期搜索"><select id="filter" aria-label="筛选">
<option value="all">全部场景</option><option value="auto">自动变化</option><option value="quiet">静态观察组</option>
<option value="unknown">首变缺失</option><option value="miss">有漏采</option><option value="warn">异常或缺测</option>
<option value="slow">优化后拖动低于 60 FPS</option></select><select id="sort" aria-label="排序">
<option value="name">按名称</option><option value="drag_fps">拖动变化 FPS</option><option value="delta">拖动变化 FPS 增量</option>
<option value="drag_publish_fps">发布 FPS</option><option value="content_fps">内容 FPS</option><option value="first_change_ms">首变延迟</option>
<option value="drag_first_ms">拖动首变</option><option value="drag_p95_us">拖动间隔 P95</option></select>
<button id="reverse">升序 ↑</button><output id="count"></output></nav>
<div class="scroll"><table><thead><tr><th>场景 · 展开查看证据</th><th>拖动变化 FPS</th><th>发布 FPS</th><th>内容 FPS</th><th>首变 ms</th><th>拖动首变 ms</th><th>漏采 次</th></tr></thead>
<tbody id="body"></tbody></table></div><footer>排序采用优化后数据。拖动变化 FPS 增量为优化后减优化前。顶部汇总只包含通过对应检查且两边有值的 Gallery 配对。</footer></main>
<script>
const data=@DATA@;
const el=id=>document.getElementById(id), fmt=(v,p=2)=>v==null?'—':v.toFixed(p);
const text=v=>String(v??'—').replaceAll('&','&amp;').replaceAll('<','&lt;').replaceAll('>','&gt;');
const tags=row=>{
 const rs=row.runs, any=predicate=>rs.some(predicate), auto=any(r=>r.last500ms_pre_changes>0);
 return {auto,quiet:!auto&&rs.every(r=>r.last500ms_pre_changes===0),unknown:any(r=>r.first_change_ms==null),
 miss:any(r=>r.missed||r.drag_missed), warn:any(r=>r.error||r.trace_error||r.drag_error),
 slow:row.runs[1].drag_fps!=null&&row.runs[1].drag_fps<60};
};
function detail(r,i){
 const a=r.action||{};
 const action=[a.target,a.keys,a.hold,a.hover?'悬停':'',a.drop?'拖放':''].filter(Boolean).join(' · ');
 return '<div><b>'+(i?'优化后':'优化前')+'</b>　'+text([r.error,r.trace_error,r.drag_error].filter(Boolean).join(' · ')||'通过')+
 '<p>动作　'+text(action)+'</p><p>预期　'+text(a.expected)+'</p><p>实际　'+text(r.observed)+'</p>'+
 '<p>触发　'+text(r.trigger)+'　有效 '+text(r.timed)+' / '+text(r.triggers)+'　操作前变化 '+text(r.last500ms_pre_changes)+' 次</p>'+
 '<p>内容变化 '+text(r.changes)+' 次 / '+fmt(r.seconds,3)+' s　拖动变化 '+text(r.drag_changes)+' 次 / '+fmt(r.drag_seconds,3)+' s</p>'+
 '<p>拖动间隔 P95　'+fmt(r.drag_p95_us==null?null:r.drag_p95_us/1000,3)+' ms　超过 25 ms 共 '+text(r.drag_over25ms)+' 次</p>'+
 (r.links||[]).map(([label,url])=>'<a target="_blank" rel="noopener" href="'+url+'">'+text(label)+'</a>').join('')+'</div>';
}
let direction=1;
function draw(){
 const query=el('query').value.trim().toLowerCase(), filter=el('filter').value, sort=el('sort').value;
 const value=({runs:[a,b]})=>sort==='delta'?(a.drag_fps==null||b.drag_fps==null?null:b.drag_fps-a.drag_fps):b[sort];
 const rows=data.filter(r=>(filter==='all'||tags(r)[filter])&&[r.name,...r.runs.map(x=>JSON.stringify(x.action||{}))].join(' ').toLowerCase().includes(query));
 rows.sort((a,b)=>{
   if(sort==='name')return direction*a.name.localeCompare(b.name);
   const x=value(a),y=value(b);
   return x==null||y==null?Number(x==null)-Number(y==null):direction*(x-y);
 });
 el('count').textContent=rows.length+' / '+data.length;
 el('body').innerHTML=rows.map(({name,runs},index)=>{
   const t=tags({runs}), badge=(key,title)=>t[key]?'<i class="'+(key==='warn'?'bad':'')+'">'+title+'</i>':'';
   function pair(k,p=2){
     const [a,b]=runs.map(r=>r[k]);
     const c=k==='drag_fps'&&a!=null&&b!=null&&b!==a?(b>a?'good':'down'):'';
     return '<td><span>'+fmt(a,p)+' → </span><b class="'+c+'">'+fmt(b,p)+'</b></td>';
   }
   const missed=r=>text(r.missed)+' / '+text(r.drag_missed);
   return '<tr class="main"><td><button aria-expanded="false" aria-controls="row'+index+'">＋ '+text(name)+'</button>'+
    badge('auto','自动变化')+badge('unknown','首变缺失')+badge('warn','异常')+'</td>'+
    pair('drag_fps')+pair('drag_publish_fps')+pair('content_fps')+pair('first_change_ms',3)+pair('drag_first_ms',3)+
    '<td><span>'+missed(runs[0])+' → </span>'+missed(runs[1])+'</td></tr>'+
    '<tr hidden class="extra" id="row'+index+'"><td colspan="7"><div class="pair">'+runs.map(detail).join('')+'</div></td></tr>';
 }).join('');
}
el('body').onclick=ev=>{
 const b=ev.target.closest('button');if(!b)return;
 const row=el(b.getAttribute('aria-controls'));row.hidden=!row.hidden;
 b.setAttribute('aria-expanded',String(!row.hidden));b.textContent=(row.hidden?'＋':'−')+b.textContent.slice(1);
};
for(const id of ['query','filter','sort'])el(id).addEventListener('input',draw);
el('reverse').onclick=()=>{direction*=-1;el('reverse').textContent=direction===1?'升序 ↑':'降序 ↓';draw()};
draw();
</script></html>"""


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("root",type=Path)
    root = cli.parse_args().root
    (root / "index.html").write_text(render(root),encoding="utf-8")
    print(root / "index.html")
