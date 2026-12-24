"""Drive the unified shell through QMP. Use an isolated home and real Files/Editor windows."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)

    def query(text):
        s.wait(r'P15_FRAME epoch=\d+ overlay=8 ', s.key('alt', 'spc'))
        for ch in text:
            if ch in '+*':
                s.key('shift', 'equal' if ch == '+' else '8')
            else:
                s.key('spc' if ch == ' ' else ch)
        time.sleep(.25)

    def enter(text, expect):
        query(text)
        start = s.key('ret')
        s.wait(expect, start)
        time.sleep(.4)
        return start

    def tap(x, y):
        click(proc, (2*x, 2*y))
        time.sleep(.28)

    editor = True

    def text_pixels():
        time.sleep(.3)
        dest = work/'doc.ppm'
        qmp(proc, 'screendump', filename=str(dest), format='ppm')
        data = dest.read_bytes().split(b'\n', 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        if editor:
            return b''.join(data[3*(row*W+570):3*(row*W+820)] for row in range(306, 351))
        return b''.join(data[3*(row*W+40):3*(row*W+290)] for row in range(380, 425))

    def edit(text):
        tap(430 if editor else 100, 308)
        s.key('ctrl', 'a')
        for ch in text:
            s.key(ch)
        return text_pixels()

    query('terminal')
    s.shot('terminal')
    pinned, = s.wait('SHELL_PIN 8 ([01])', s.key('ctrl', 'p'))
    tap(898, 208)
    s.wait('SHELL_PIN 8 '+str(1-int(pinned)))
    s.key('esc')

    # Real arithmetic via the seat and an explicit Enter; compare paste with
    # a known manual input. Work in a pre-existing, unsaved Editor document.
    s.wait('P11_READY key=editor ', s.key('alt', 'e'))
    s.wait('P14_COMMIT app=12 x=4 y=184 w=2552')
    twenty = edit('20')
    if twenty == edit('draft'):
        raise RuntimeError('No editor input')
    query('2+3*6')
    s.shot('expression')
    s.wait('P24_ANSWER copied', s.key('ret'))
    tap(430 if editor else 100, 308)
    s.key('ctrl', 'a')
    s.key('ctrl', 'v')
    if twenty != text_pixels():
        raise RuntimeError('Expected pasted result of 20')
    draft = edit('draft')
    s.wait('P14_SPACE space=2 move=0', s.key('alt', '2'))
    # A launcher token is mapped by the trusted shell to an existing file.
    # Check contents, not just launch status, and never leak names to serial.
    start = len(s.log())
    query('seedone')
    rows, elapsed = s.wait(r'P24_INDEX rows=(\d+) ms=(\d+)', start)
    if int(rows) < 442:
        raise RuntimeError('Home index did not include both test documents')
    print(f'P24 index with {rows} entries in {elapsed}ms')
    s.shot('file-result')
    start = s.key('ret')
    s.wait('P24_DOCUMENT delivered', start)
    s.wait('P11_READY key=files ', start)
    s.wait('P14_COMMIT app=8 x=4 y=184 w=2552', start)
    time.sleep(.65)
    editor = False
    s.shot('opened')
    tap(430 if editor else 100, 308)
    s.key('end')
    # Files uses a plain text area while the code editor has a gutter.
    # Compare to the same known text entered in Files at identical geometry.
    first = text_pixels()
    if first != edit('20'):
        raise RuntimeError('Files did not open the requested content')
    unsaved = edit('changed')
    enter('seedtwo', 'P24_DOCUMENT delivered')
    s.wait('P18_TAB active=1')
    s.shot('second')
    if unsaved == first or text_pixels() == unsaved:
        raise RuntimeError('Second document did not open')
    enter('seedone', 'P24_DOCUMENT delivered')
    s.wait('P18_TAB active=0')
    tap(430 if editor else 100, 308)
    s.key('end')
    if text_pixels() != unsaved:
        raise RuntimeError('Opening a file overwrote an unsaved tab')
    s.shot('preserved')
    query('recent')
    s.shot('recent')
    s.key('esc')
    # Search and switch to the prior workspace through the actual window command.
    editor = True
    enter('window editor', 'P15_ACTION source=8 op=15 ')
    tap(430 if editor else 100, 308)
    s.key('end')
    if draft != text_pixels():
        raise RuntimeError('The Editor draft changed')
    if 'seedone' in s.log() or 'seedtwo' in s.log() or s.log().count('P11_START key=files') != 1:
        raise RuntimeError('Unexpected path disclosure or multiple instances')
    enter('tokyo', 'P16_THEME theme=tokyo preview=0')
    s.shot('theme')
    enter('plugins', 'P19_MENU open')
    s.shot('plugins')
    s.key('esc')
    enter('session', 'P20_MENU open')
    s.key('esc')
    s.log()
    print('PASS P24 query, arithmetic, clipboard, home file opens, tab reuse, drafts, window switch, preset and tool actions')


if __name__ == '__main__':
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root.resolve(), work/'root')
        home = args.root/'home/misa'
        docs = home/'Documents'
        docs.mkdir(parents=True, exist_ok=True)
        for i in range(440):
            (home/f'entry{i:04d}').write_text('test')
        (home/'seedone.txt').write_text('20')
        (docs/'seedtwo.txt').write_text('welcome')
        boot(args, work, exercise)
        for path, content in [('seedone.txt', b'20'), ('Documents/seedtwo.txt', b'welcome')]:
            data = subprocess.check_output(['debugfs', '-R', 'cat /home/misa/'+path, work/'wayland.img'])
            if data != content:
                raise RuntimeError('Unrequested document save')
