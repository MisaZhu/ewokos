"""Guest key-to-visible-Notes latency and distinct accepted Files frames on a private disk."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat
from test_wayland_p20_perf import patch, stats


# Sample the *accepted* desktop at the first Notes glyph or Files row labels.
# No pointer, clock, shell decoration, save indicator or scrolling sidebar.
# Require an attached buffer from the intended focused app before sampling.
PROBE = r"""
static uint64_t input30;
static unsigned actor30, event30, commit30, pending30, key30;
void mark30(unsigned app,unsigned code) {
    if(actor30!=app) { event30=commit30=pending30=0; actor30=app; }
    input30=trace_us();
    key30=code;
    event30++;
}
void committed30(unsigned app) {
    if(app==actor30 && event30) { pending30=1; commit30++; }
}
static void accept30(void) {
    if(!pending30 || !focus || focus->conn->app!=actor30) return;
    uint64_t now=trace_us();
    pending30=0;
    unsigned hash=2166136261u;
    int typing=actor30==1;
    for(int y=330;y<(typing ? 390:1110);y+=typing ? 1:7)
        for(int x=528;x<(typing ? 590:740);x+=typing ? 1:3)
            hash=(hash^desktop->buffer[y*desktop->w+x])*16777619u;
    klog("P30_OUT app=%u event=%u code=%u commit=%u t=%llu dt=%u hash=%u\n",
        actor30,event30,key30,commit30,now,(unsigned)(now-input30),hash);
}
"""


def build(args, tmp):
    if sys.platform == 'darwin':
        subprocess.run(['cp', '-cR', PORT.parent/'system', tmp/'system'], check=True)
    else:
        shutil.copytree(PORT.parent/'system', tmp/'system', symlinks=True)
    app = tmp/'system/xwin/apps/ewwayd'
    marker = 'int native_present(void) {'
    patch(app/'native.c', marker, PROBE + marker)
    marker = 'int status=push_head(head,now);'
    patch(app/'native.c', marker, marker+'\n        if(!status && !i) accept30();')
    marker = 'int down=ev->state==XIM_STATE_PRESS;'
    patch(app/'input.c', marker, marker+'''
    if(down && keyboard && keyboard->conn->app==1 && (code==30 || code==14)) {
        extern void mark30(unsigned,unsigned); mark30(1,code);
    }''')
    marker = 'if(b>=MOUSE_BUTTON_SCROLL_UP && b<=MOUSE_BUTTON_SCROLL_RIGHT) {'
    patch(app/'input.c', marker, marker+'''
        if(pointer->conn->app==8) { extern void mark30(unsigned,unsigned); mark30(8,b); }''')
    marker = 'c->snapshot_source=mapped ? NULL:b;'
    patch(app/'server.c', marker, marker+'''
    if(p==focus) { extern void committed30(unsigned); committed30(c->app); }''')
    with (args.output/'build.log').open('w') as stream:
        subprocess.run(['make', '-j6', '-C', app, 'ARCH=aarch64', 'HW=virt',
                        'EW_P5_TRACE=yes', 'all'], stdout=stream, stderr=subprocess.STDOUT, check=True)
    args.root = shutil.copytree(args.root.resolve(), tmp/'root')
    shutil.copy2(tmp/'system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd', args.root/'apps/ewwayd/ewwayd')
    home = args.root/'home/misa'
    home.mkdir(parents=True, exist_ok=True)
    for i in range(440):
        (home/f'P30-row-{i:04d}').write_text('fixture')


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    record = r'P30_OUT app={} event={} code=(\d+) commit=(\d+) t=(\d+) dt=(\d+) hash=(\d+)'
    seat.wait('P11_READY key=notes ', seat.key('f2'))
    seat.wait('P14_COMMIT app=1 x=4 y=184 w=2552 h=1080')
    click(proc, (840, 620))
    keys = []
    for i in range(args.samples):
        start = len(seat.log())
        qmp(proc, 'send-key', keys=[dict(type='qcode', data='backspace' if i%2 else 'a')],
            **{'hold-time': 20})
        time.sleep(.04)
        entry = list(map(int, seat.wait(record.format(1, i+1), start)))
        if entry[0] != (14 if i%2 else 30) or (i>1 and entry[-1]!=keys[i-2][-1]):
            raise RuntimeError(f'Unexpected key or Notes pixels at {i}: {entry}')
        keys.append(entry)
        if i<2:
            seat.shot('erased' if i else 'typed')
    if keys[0][-1] == keys[1][-1]:
        raise RuntimeError('No glyph change')
    print('Notes input ms', stats([r[3]/1000 for r in keys]), flush=True)

    seat.wait('P14_SPACE space=2 move=0', seat.key('alt','2'))
    seat.wait(r'P15_FRAME epoch=\d+ overlay=8 ', seat.key('alt','spc'))
    for c in 'files':
        seat.key(c)
    seat.wait('P11_READY key=files ', seat.key('ret'))
    seat.wait('P14_COMMIT app=8 x=4 y=184 w=2552 h=1080')
    move(proc, 500, 720)

    def rows(name):
        seat.shot(name)
        path = work/'rows.ppm'
        qmp(proc, 'screendump', filename=str(path), format='ppm')
        data = path.read_bytes().split(b'\n', 3)[3]
        if len(data)!=W*H*3:
            raise RuntimeError('Unexpected screen dimensions')
        return b''.join(data[3*(y*W+528):3*(y*W+740)] for y in range(330,1110))

    before = rows('before')
    traces = {}
    results = {}
    count = 240
    for direction in ('down','up'):
        start = len(seat.log())
        begin = time.monotonic()
        for n in range(count):
            time.sleep(max(0, begin+n*.008-time.monotonic()))
            for down in (True,False):
                qmp(proc, 'input-send-event', events=[
                    dict(type='btn',data=dict(button='wheel-'+direction,down=down))])
        after = rows(direction)
        if len(set(after))<8 or (after==before) != (direction=='up'):
            raise RuntimeError('Row positions did not advance or recover')
        frames = [list(map(int,r)) for r in re.findall(record.format(8,r'(\d+)'),seat.log()[start:])]
        traces[direction] = frames
        if len(frames)<2:
            raise RuntimeError('Insufficient Files frames')
        changes = [r for i,r in enumerate(frames) if not i or r[-1]!=frames[i-1][-1]]
        intervals = [b[3]-a[3] for a,b in zip(changes,changes[1:])]
        elapsed = frames[-1][3]-frames[0][3]
        if elapsed<1500000 or not intervals:
            raise RuntimeError('Short or static scroll')
        results[direction] = dict(fps=len(intervals)*1e6/elapsed, accepted=len(frames),
                                  changes=len(changes), duration_us=elapsed,
                                  intervals_ms=stats([n/1000 for n in intervals]))
        print(direction, results[direction], flush=True)
    metrics = dict(samples=len(keys), key_ms=stats([r[3]/1000 for r in keys]),
                   rows=440, events_per_direction=count, scroll=results)
    (args.output/'raw.json').write_text(json.dumps(dict(keys=keys,scroll=traces)))
    (args.output/'metrics.json').write_text(json.dumps(metrics,indent=2))
    if metrics['key_ms']['p95']>50 or min(r['fps'] for r in results.values())<60:
        raise RuntimeError('P30 latency or FPS target missed')
    print('PASS P30 Notes typing and Files scrolling')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--root', type=Path, default=PORT/'system/build_aarch64_wayland')
    parser.add_argument('--kernel', type=Path, default=PORT/'kernel/kernel8.img')
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--hvf', action='store_true')
    parser.add_argument('--samples',type=int,default=100)
    parser.add_argument('--timeout',type=int,default=20)
    args = parser.parse_args()
    if args.samples<100 or args.samples%2:
        parser.error('Require at least 100 samples in pairs')
    args.output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        work = Path(temp)
        build(args,work)
        boot(args,work,exercise)
