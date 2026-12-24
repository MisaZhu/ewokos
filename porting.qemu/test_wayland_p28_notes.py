"""QMP and offline verification of the Notes library on disposable disks."""
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, qmp
from test_wayland_native import boot, boot_image
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    s = Seat(proc, work, timeout)
    s.wait(r'P15_FRAME epoch=\d+ overlay=8 ',s.key('alt','spc'))
    for letter in 'notes':
        s.key(letter)
    s.wait('P11_READY key=notes ',s.key('ret'))
    x,y = map(int,s.wait(r'P14_COMMIT app=1 x=(\d+) y=(\d+) w=2552 h=1080'))
    time.sleep(.45)

    def hit(a,b):
        click(proc,(x+2*a,y+2*b))
        time.sleep(.3)

    def pixels():
        path = work/'notes.ppm'
        qmp(proc,'screendump',filename=str(path),format='ppm')
        data = path.read_bytes().split(b'\n',3)[3]
        if len(data)!=3*W*H:
            raise RuntimeError('Unexpected framebuffer')
        return b''.join(data[3*(W*row+x+532):3*(W*row+x+822)] for row in range(y+148,y+240))

    if work.name=='restart':
        s.wait('P28_NOTES loaded=2 damaged=0')
        s.shot('restored')
        # The newest saved note opens automatically. Editing after a restart
        # must append to its text, not start a third note.
        hit(500,88)
        s.key('end')
        mark=s.key('z')
        s.wait(r'P28_NOTE saved=1 revision=\d+ verified=1',mark)
        hit(274,34)
        hit(450,150)
        s.wait(r'P28_NOTE saved=2 revision=\d+ verified=1',s.key('x'))
        s.wait(r'P28_NOTE saved=2 revision=\d+ verified=1',s.key('y'))
        hit(1240,34)
        hit(1100,300)
        s.shot('confirm')
        hit(562,302)
        if 'P28_NOTE removed' in s.log():
            raise RuntimeError('Cancelled removal changed the library')
        hit(1240,34)
        hit(1100,300)
        hit(712,302)
        s.wait('P28_NOTE removed=2')
        s.shot('deleted')
        return

    s.wait('P28_NOTES loaded=0 damaged=0')
    hit(500,160)
    s.key('shift','3')
    s.key('spc')
    for c in 'alpha':
        s.key(c)
    s.wait(r'P28_NOTE saved=0 revision=\d+ verified=1')
    s.shot('first')
    raw = pixels()
    hit(430,34)
    s.shot('preview')
    if raw==pixels():
        raise RuntimeError('Markdown preview identical to plain text')
    hit(430,34)
    hit(274,34)
    hit(450,150)
    for c in 'beta':
        s.key(c)
    s.wait(r'P28_NOTE saved=1 revision=\d+ verified=1')
    s.shot('second')
    hit(90,86)
    for c in 'alpha':
        s.key(c)
    s.shot('search')
    s.key('ret')
    time.sleep(.35)
    s.shot('returned')
    if pixels()!=raw:
        raise RuntimeError('Search did not restore the first note and caret')
    # A document switch must not alter or overwrite the search result.
    if s.log().count('P11_START key=notes\n')!=1:
        raise RuntimeError('Notes restarted')
    hit(1240,34)
    s.shot('actions')


def contents(disk,slot):
    records=[]
    for side in 'ab':
        data=subprocess.check_output(['debugfs','-R',f'cat /home/misa/.ewnotes/{slot:02d}.{side}',disk],
                                     stderr=subprocess.DEVNULL)
        if not data:
            continue
        header,body=data.split(b'\n',1)
        magic,rev,check=header.split()
        h=2166136261
        for byte in body:
            h=((h^byte)*16777619)&0xffffffff
        if magic!=b'EWNT1' or int(check,16)!=h:
            raise RuntimeError('Invalid record')
        records.append((int(rev,16),body))
    return max(records)[1]


if __name__=='__main__':
    args=arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        boot(args,work,exercise)
        disk=work/'wayland.img'
        if contents(disk,0)!=b'# alpha' or contents(disk,1)!=b'beta':
            raise RuntimeError('Unexpected autosave contents')
        restart=work/'restart'
        restart.mkdir()
        args.output/='restart'
        boot_image(args,restart,exercise,disk,snapshot=False)
        if contents(disk,0)!=b'# alpha' or contents(disk,1)!=b'betaz':
            raise RuntimeError('Lost library or current document')
        listing=subprocess.check_output(['debugfs','-R','ls -p /home/misa/.ewnotes',disk])
        if b'/02.a/' in listing or b'/02.b/' in listing:
            raise RuntimeError('Deleted note left a version behind')
        print('PASS P28 Notes verified autosave, Markdown, search, restart, cancelled and confirmed removal')
