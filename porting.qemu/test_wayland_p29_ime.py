"""P29 keyboard and candidate targets on three private 2560×1440 disks."""
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp, button, move
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


THEMES = {'forest': '9ccfa6', 'default': '2462be', 'contrast': 'ffff00'}


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(f'P16_INIT theme={work.name} ')
    accent = bytes.fromhex(THEMES[work.name])
    s.wait('P11_READY key=notes ', s.key('f2'))
    s.wait('P14_COMMIT app=1 x=4 y=184 w=2552 h=1080')
    time.sleep(.4)
    click(proc, (724, 474))
    s.wait('P14_COMMIT app=1 x=4 y=184 w=2552 h=520', s.key('ctrl', 'alt', 'k'))
    s.wait('IME_MODE 1', s.key('ctrl', 'spc'))

    def crop(x, y, w, h):
        time.sleep(.15)
        path = work/'ime.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        raw = path.read_bytes().split(b'\n', 3)[3]
        if len(raw) != W*H*3:
            raise RuntimeError('Expected 2560x1440')
        return b''.join(raw[3*(row*W+2*x):3*(row*W+2*(x+w))]
                        for row in range(2*y, 2*(y+h)))

    def tap(x, y):
        marker = len(s.log())
        click(proc, (2*x, 2*y))
        return marker

    def strip():
        return crop(436, 399, 408, 40)

    s.key('n')
    s.key('i')
    first = strip()
    if first.count(accent) < 6500 or crop(282, 658, 68, 48).count(accent) < 6000:
        raise RuntimeError('First choice or active IME lacks theme accent')
    s.shot('pinyin')
    if work.name != 'forest':
        s.wait('IME_COMMIT', tap(467, 419))
        return

    tap(775, 376)
    s.shot('page-two')
    if strip() == first:
        raise RuntimeError('Next page did not replace candidates')
    tap(720, 376)
    if strip() != first:
        raise RuntimeError('Previous page did not restore candidates')
    mark = tap(828, 376)
    if strip().count(accent) > 500 or 'IME_COMMIT' in s.log()[mark:]:
        raise RuntimeError('Cancel did not clear preedit without a commit')

    for c in 'nihao':
        s.key(c)
    s.shot('phrase')
    if strip().count(accent) < 48000:
        raise RuntimeError('Phrase does not occupy the whole strip')
    # Far end was previously an invisible sixth choice.
    start = tap(812, 419)
    s.wait('IME_COMMIT', start)
    s.wait(r'P28_NOTE saved=1 revision=\d+ verified=1', start)
    s.shot('committed')
    s.key('v')
    s.shot('unmatched')
    s.key('esc')
    s.wait('IME_MODE 0', s.key('ctrl', 'spc'))
    move(proc, 632, 1052)
    button(proc, True)
    if crop(284, 505, 64, 42).count(accent) < 6500:
        raise RuntimeError('Held q lacks pressed selection background')
    s.shot('held')
    button(proc, False)
    if crop(284, 505, 64, 42).count(accent) > 500:
        raise RuntimeError('Key stayed selected after release')
    s.wait('IME_MODE 1', s.key('ctrl', 'spc'))
    s.key('n')
    s.key('i')
    start = s.key('alt', 'e')
    s.wait('P11_READY key=editor ', start)
    time.sleep(.5)
    if strip() == first or 'IME_COMMIT' in s.log()[start:]:
        raise RuntimeError('Focus transfer kept the Notes composition')
    s.shot('focus-changed')


if __name__ == '__main__':
    args = arguments()
    base = args.output
    for name in THEMES:
        with tempfile.TemporaryDirectory() as tmp:
            work = Path(tmp)/name
            work.mkdir()
            args.output = base/name
            disk = work/'image'
            subprocess.run(['mke2fs', '-q', '-F', '-t', 'ext3', '-b', '4096', '-I', '128',
                            '-d', args.root, disk, '512M'], check=True)
            owner = guest_home(args.root, disk, install=True)
            conf = '/home/misa/.config'
            desktop = conf+'/ewdesktop'
            theme = desktop+'/theme.json'
            (work/'theme.json').write_text(json.dumps({'theme': name}))
            commands = [f'mkdir {conf}', f'mkdir {desktop}', f'write theme.json {theme}']
            for path in [conf, desktop, theme]:
                for field in ['uid', 'gid']:
                    commands.append(f'set_inode_field {path} {field} {owner[field]}')
            if name == 'contrast':
                init = (args.root/'etc/init.rd').read_text()
                (work/'init.rd').write_text('@export NSH_LANG=zh\n'+init)
                commands += ['rm /etc/init.rd', 'write init.rd /etc/init.rd']
            subprocess.run(['debugfs', '-w', '-f', '-', disk], input='\n'.join(commands)+'\n',
                           cwd=work, text=True, check=True)
            boot_image(args, work, exercise, disk)
    print('PASS P29 soft-key feedback, paging, cancel, phrase persistence, focus, light/dark/high contrast')
