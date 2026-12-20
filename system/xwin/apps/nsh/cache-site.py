"""Build an inert, text-only HTML cache from official nsh.dev static pages."""
from pathlib import Path
import re, html, json, sys

def extract(filename):
    source = Path(filename).read_text()
    title = re.search(r'<title.*?>(.*?)</title>',source).group(1)
    content = re.search(r'<main\b[^>]*>(.*?)</main>',source,re.S).group(1)
    content = re.sub(r'<(script|style|svg)\b[^>]*>.*?</\1>', '', content, flags=re.S)
    lines = []
    for tag,body in re.findall(r'<(h[123]|p)\b[^>]*>(.*?)</\1>',content,re.S):
        text = ' '.join(html.unescape(re.sub('<[^>]+>', '', body)).split())
        if text:
            lines.append(f'<{tag}>{html.escape(text)}</{tag}>')
    return dict(title=html.unescape(title), html='\n'.join(lines))

pages = {"https://nsh.dev":extract(sys.argv[1]),"https://nsh.dev/gallery":extract(sys.argv[2])}
Path('res/offline.json').write_text(json.dumps(pages, ensure_ascii=False, indent=2)+'\n')
