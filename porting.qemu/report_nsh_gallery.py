"""Render test_nsh_gallery_all.py output as a self-contained offline index."""
import argparse
from html import escape
import json
from pathlib import Path
from string import Template
from urllib.parse import quote


PAGE = Template("""<!doctype html>
<html lang="zh-CN">
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Native Shell Gallery · EwokOS 验收报告</title>
<style>
*{box-sizing:border-box}
body{margin:0 auto;max-width:1550px;padding:36px 4vw;background:#f3f5f7;color:#152839;
font:15px/1.55 system-ui,sans-serif}
header small{font:bold 13px monospace;letter-spacing:1px;color:#375c74}
h1{margin:.3em 0;font-size:clamp(24px,4vw,42px);line-height:1.2}
p{max-width:70em;color:#425367}
nav,footer,.line{display:flex;align-items:center;gap:12px;flex-wrap:wrap}
nav{margin:24px 0 16px}
input,select{border:1px solid #bccad4;border-radius:8px;padding:10px;background:white;font:inherit;color:inherit}
input{width:min(340px,100%)}
main{display:grid;grid-template-columns:repeat(auto-fill,minmax(min(100%,340px),1fr));gap:20px}
article{background:white;border:1px solid #dce3eb;border-radius:14px;overflow:hidden}
.line,footer{justify-content:space-between;padding:14px 16px}
h2{font-size:18px;margin:0}
b{font-size:13px;border-radius:6px;padding:3px 9px;background:#dcf5e9;color:#125c44}
[data-status=failed] b{background:#ffe5df;color:#942923}
[data-status=missing] b{background:#fff0c5;color:#835202}
/* 2560x1440 guest, window at (740,326) including the title bar. */
.preview{display:block;position:relative;aspect-ratio:1080/891;overflow:hidden;background:#e9eff3}
.preview img{position:absolute;width:237.037%;left:-68.519%;top:-36.588%}
.preview:focus-visible{outline:4px solid #2666c2;outline-offset:-4px}
footer,output{font-size:13px;color:#485f73}
a{color:#165dab;text-underline-offset:3px}
article p{padding:0 16px;overflow-wrap:anywhere}
</style>
<header>
<small>EWOKOS / QEMU AARCH64 / XSERVERD</small>
<h1>Native Shell Gallery</h1>
<strong>共 $total 项记录　通过 $passed　失败 $failed　证据不全 $missing</strong>
<p>逐页启动官方 Gallery，检查选中的示例、模块加载、可见内容及画面像素。
$description
点击窗口预览可查看原始截图。</p>
</header>
<nav>
<input id="search" type="search" placeholder="搜索示例、模块或错误" aria-label="搜索示例">
<select id="status" aria-label="筛选结果">
<option value="">全部结果</option><option value="passed">通过</option>
<option value="failed">失败</option><option value="missing">证据不全</option>
</select>
<output id="count" aria-live="polite"></output>
<a href="pages.jsonl">原始记录</a>
</nav>
<main>$cards</main>
<script>
const search = document.getElementById("search");
const statusFilter = document.getElementById("status");
function update(){
  const term = search.value.trim().toLowerCase();
  let count = 0;
  for(const card of document.querySelectorAll("article")){
    card.hidden = !card.textContent.toLowerCase().includes(term) ||
      (statusFilter.value && card.dataset.status !== statusFilter.value);
    if(!card.hidden) count++;
  }
  document.getElementById("count").textContent = "显示 " + count + " 项";
}
search.addEventListener("input",update);
statusFilter.addEventListener("change",update);
update();
</script>
</html>
""")


def link(path):
    return quote(path.name, safe="")


def render(directory):
    records = [json.loads(line) for line in (directory / "pages.jsonl").read_text(encoding="utf8").splitlines()
               if line.strip()]
    interactive = any("action" in r for r in records)
    native = any("xwin" in r for r in records)
    logs = {f.stem.partition("-")[2]: f for f in directory.glob("[0-9][0-9]-*.log")}
    cards = []
    counts = dict(passed=0, failed=0, missing=0)
    for record in records:
        name = record["name"]
        filename = record.get("image") or ""
        image = directory / Path(filename).name
        log = image.with_suffix(".log") if filename else logs.get(name)
        has_image = filename and image.suffix == ".png" and image.is_file()
        has_log = log and log.is_file() and log.stat().st_size
        error = record.get("error") or ""
        action = record.get("action") or {}
        observed = record.get("observed")
        widget = record.get("xwin") or {}
        before = directory / Path(record.get("before") or "").name
        has_before = before.suffix == ".png" and before.is_file()
        hits = record.get("hits") or []
        incomplete = native and (not widget.get("painted") or not widget.get("body")
                      or interactive and (not hits or not has_before or
                         (name != "Sound" and not record.get("redraw"))))
        if error or not record.get("loaded"):
            status, label = "failed", "失败"
        elif incomplete or not has_image or not has_log or (interactive and (not action or not observed)):
            status, label = "missing", "证据不全"
        else:
            status, label = "passed", "通过"
        counts[status] += 1
        prefix = log.stem.partition("-")[0] if log else ""
        title = escape(name)
        card = f'<article data-status="{status}"><div class="line"><h2>{escape(prefix)} {title}</h2><b>{label}</b></div>'
        if has_image:
            card += (f'<a class="preview" href="{link(image)}" target="_blank" rel="noopener">'
                     f'<img loading="lazy" src="{link(image)}" alt="{title} 窗口，点击查看原图"></a>')
        else:
            card += "<p>缺少截图</p>"
        if has_before and has_image:
            pixels = "内容区像素有变化" if record.get("pixels_changed") else "内容区像素相同"
            card += (f'<p><a href="{link(before)}">操作前</a> · <a href="{link(image)}">操作后</a>'
                     f' · {pixels}</p>')
        if widget:
            body = "、".join(f"{k} × {v}" for k,v in widget.get("body", {}).items())
            redraw = record.get("redraw") or {}
            card += (f'<p><strong>nsh-xwin</strong> · {int(widget["live"])} 个控件 · '
                     f'首帧绘制 {int(widget["painted"])} 次')
            if redraw:
                card += f' · 结果帧绘制 {int(redraw["painted"])} 次'
            card += f'<br>内容区　{escape(body)}</p>'
            if hits:
                events = " → ".join(f'{h["control"]} #{h["id"]} {h["kind"]}' for h in hits if h.get("control"))
                card += f'<p>Widget++ 命中 {len(hits)} 次<br>{escape(events)}</p>'
        if action:
            command = action.get("target", "")
            if action.get("hover"):
                command = "悬停 " + command
            if action.get("drop"):
                command += " → 拖放到 " + action["drop"]["target"]
            if action.get("hold"):
                command += " → 按住 " + action["hold"]
            if action.get("keys"):
                command += " → " + repr(action["keys"])
            card += f'<p>操作　{escape(command)}<br>预期　{escape(action.get("expected", ""))}<br>观察　{escape(str(observed or "未观察到预期变化"))}</p>'
        if error:
            card += f"<p>{escape(error)}</p>"
        detail = escape(record.get("module", ""))
        if "seconds" in record:
            detail += f' · {record["seconds"]:.2f} 秒'
        log_link = f'<a href="{link(log)}">串口日志</a>' if has_log else "缺少日志"
        card += f"<footer><span>{detail}</span>{log_link}</footer></article>"
        cards.append((prefix or "zz", card))
    description = ("通过表示通过本页列出的 QMP 交互场景，在输入后观察到预期变化。额外操作及平台服务需另行验证。"
                   if interactive else "通过表示该页完成启动和渲染检查，交互、动画及平台服务仍需单独验证。")
    if native:
        description += " nsh-xwin 检查原生控件的逐帧绘制计数。"
        if interactive:
            description += "交互检查原生命中和预期状态变化。Sound 单独检查非静音立体声 PCM 输出。像素变化仅供对照。"
    page = PAGE.substitute(description=description, total=len(cards), cards="\n".join(c for _, c in sorted(cards)), **counts)
    dest = directory / "index.html"
    dest.write_text(page, encoding="utf8")
    print(dest, counts)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path, help="Directory containing pages.jsonl, PNGs and serial logs")
    render(parser.parse_args().directory)
