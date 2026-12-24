"""Measure P12 or P20 guest input-to-accepted-frame latency on a private disk."""
import argparse
import json
import math
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import PORT, boot


def patch(path, old, new):
    src = path.read_text()
    if src.count(old) != 1:
        raise RuntimeError(f'Expected one {old!r} in {path}')
    path.write_text(src.replace(old, new))


def build(args, tmp):
    # Never edit either source tree or the published rootfs.
    source = args.source.resolve()
    if sys.platform == 'darwin':
        subprocess.run(['cp', '-cR', source/'system', tmp/'system'], check=True)
    else:
        shutil.copytree(source/'system', tmp/'system', symlinks=True)
    app = tmp/'system/xwin/apps/ewwayd'
    shutil.copy2(PORT.parent/'system/xwin/apps/ewwayd/tests/p20-probe.inc', app)
    patch(app/'native.c', 'void native_poll(void) {',
          '#include "p20-probe.inc"\nvoid native_poll(void) {\n    p20_poll();')
    patch(app/'native.c', 'int status=push_head(head,now);',
          '''int status=push_head(head,now);
        if(!status) {
            uint64_t done=trace_us();
            klog("P20_ACCEPT code=%u space=%d t=%llu dt=%u\\n",p20_code,wm_space+1,done,
                (unsigned)(done-p20_input));
        }''')
    for marker in ['int down=ev->state==XIM_STATE_PRESS;',
                   'int down=ev->state==MOUSE_STATE_DOWN && !button && !decorating;']:
        code = 'code' if 'XIM' in marker else '0'
        patch(app/'input.c', marker, marker+'\n    if(down) { extern void p20_mark(unsigned); p20_mark('+code+'); }')
    marker = 'int main(int argc,char **argv) {'
    patch(app/'server.c', marker, marker+'\n    if(argc>1 && !strcmp(argv[1],"native")) klog("P20_MAIN t=%llu\\n",kernel_tic_ms(0));')
    with (args.output/'build.log').open('w') as log:
        subprocess.run(['make','-j6','-C',app,'ARCH=aarch64','HW=virt','EW_P5_TRACE=yes','all'],
                       stdout=log, stderr=subprocess.STDOUT, check=True)
    args.root = shutil.copytree(args.root.resolve(), tmp/'root')
    shutil.copy2(tmp/'system/build_aarch64/virt/rootfs/apps/ewwayd/ewwayd', args.root/'apps/ewwayd/ewwayd')


SAMPLE = r'P20_SAMPLE t=(\d+) count=(\d+) cpu=(\d+) heap=(\d+) shm=(\d+)'
FRAME = r'P20_ACCEPT code=\d+ space=(\d+) t=(\d+) dt=(\d+)\s+P5_FRAME [^\n]*?area=(\d+) output_px=(\d+) compose_us=(\d+)'


def stats(values):
    data = sorted(values)
    return {k: data[math.ceil(len(data)*q)-1] for k,q in [('p50',.5),('p95',.95),('max',1)]}


def exercise(proc, work, _, timeout):
    assert 'QMP' in json.loads(proc.stdout.readline())
    qmp(proc,'qmp_capabilities')
    stream = (work/'serial.log').open()
    log = ''

    def read():
        nonlocal log
        more = stream.read()
        log += more
        if proc.poll() is not None or re.search(r'panic|P20_PROBE_FAIL|P15_NATIVE|P15_FAIL|P11_FALLBACK|SHELL_.*_FAIL',more):
            raise RuntimeError(more[-400:])
        return len(log)

    def wait(pattern, start=0):
        end = time.monotonic()+timeout
        regex = re.compile(pattern)
        while time.monotonic()<end:
            read()
            match = regex.search(log,start)
            if match:
                return match
            time.sleep(.002)
        raise TimeoutError(pattern)

    def key(*codes):
        start = read()
        qmp(proc,'send-key',keys=[dict(type='qcode',data=c) for c in codes],**{'hold-time':20})
        time.sleep(.033)
        return start

    def click(x):
        start = read()
        qmp(proc,'input-send-event', events=[
            dict(type='abs', data=dict(axis=axis,value=int((p+.5)*32768/size)))
            for axis,p,size in [('x',x,W),('y',42,H)]])
        for down in (True,False):
            qmp(proc,'input-send-event',events=[dict(type='btn',data=dict(button='left',down=down))])
            time.sleep(.02)
        return start

    def shot(name):
        time.sleep(.15)
        qmp(proc,'screendump',filename=str(work/(name+'.png')),format='png')

    def frame(start,marker=None,code=None):
        if marker:
            start = wait(marker,start).end()
        pattern = FRAME if code is None else FRAME.replace(r'code=\d+',f'code={code}')
        return list(map(int,wait(pattern,start).groups()))

    def overlay(kind):
        launcher = kind=='launcher'
        marker = ('SHELL_MENU 1' if launcher else 'SHELL_PANEL 1') if args.p12 else (
            'P15_FRAME epoch=\\d+ overlay='+('8' if launcher else '32')+' ')
        targets = (136, 2180) if 'P23_CHROME ' in log else (390, 1580)
        return frame(click(targets[0 if launcher else 1]),marker,0)

    def close():
        frame(key('esc'),None if args.p12 else r'P15_FRAME epoch=\d+ overlay=0 ',1)

    begin = int(wait(r'P20_MAIN t=(\d+)').group(1))
    first = frame(0,'SHELL_READY' if args.p12 else 'P15_READY')
    result = {'build':'p12' if args.p12 else 'p20','cold_main_to_frame_ms':first[1]/1000-begin,
              'samples':args.samples,'failures':0,'cold_apps_ms':{}}
    time.sleep(3)
    idle = read()
    time.sleep(args.idle)
    read()
    samples = [list(map(int,s)) for s in re.findall(SAMPLE,log[idle:])]
    result['idle'] = dict(seconds=args.idle,frames=len(re.findall(FRAME,log[idle:])),
        full=sum(int(f[3])==W*H for f in re.findall(FRAME,log[idle:])),
        mean_cpu_pct=sum(s[2] for s in samples)/len(samples)/10000,
        peak_heap=max(s[3] for s in samples),peak_shm=max(s[4] for s in samples),
        processes=samples[-1][1])
    shot('desktop')
    if not args.p12 and not args.workspace_only:
        crash = int(wait(r'P20_CRASH t=(\d+)',key('f9')).group(1))
        wait('P15_READY',log.index('P20_CRASH'))
        result['recovery_ms']=overlay('launcher')[1]/1000-crash
        close()
    checkpoints = []
    def checkpoint(step):
        start = key('f10')
        first = wait('P20_PROC ',start)
        finish = wait(SAMPLE,first.end())
        pattern = r'P20_PROC role=(\w+) pid=(\d+) uuid=(\d+) heap=(\d+) shm=(\d+)'
        procs = {f'{role}:{pid}:{uuid}': [int(heap),int(shm)]
                 for role,pid,uuid,heap,shm in re.findall(pattern,log[start:finish.start()])}
        if len(procs)!=int(finish.group(2)) or sum(v[0] for v in procs.values())!=int(finish.group(4)):
            raise RuntimeError('Incomplete checkpoint')
        if checkpoints and procs.keys()!=checkpoints[0]['processes'].keys():
            raise RuntimeError('Desktop process set changed during workspace switches')
        checkpoints.append(dict(switches=step,processes=procs,heap=int(finish.group(4)),shm=int(finish.group(5))))

    raw={}
    kinds=('workspace',) if args.workspace_only else ('launcher','control','workspace','activate')
    for kind in kinds:
        if kind=='workspace':
            result['cold_apps_ms']['notes']=frame(key('f2'),'SHELL_WINDOW 0 1',60)[2]/1000
            time.sleep(.6)
            result['cold_apps_ms']['calc']=frame(key('f3'),'SHELL_WINDOW 1 1',61)[2]/1000
            time.sleep(.6)
        start = read()
        if kind=='workspace':
            checkpoint(0)
        entries = raw[kind]=[]
        for i in range(args.samples):
            if kind in ('launcher','control'):
                record = overlay(kind)
                if not i:
                    shot(kind)
                close()
            elif kind=='workspace':
                target = 2-i%2
                record = frame(key('alt',str(target)),code=target+1)
                if record[0]!=target:
                    raise RuntimeError(f'Expected workspace {target}, got {record}')
            else:
                record = frame(key('alt','tab'),'SHELL_SWITCH',15)
            entries.append(record)
            if args.workspace_only and (i+1)%50==0 and i+1<args.samples:
                time.sleep(.2)
                checkpoint(i+1)
            if not i and kind in ('workspace','activate'):
                shot(kind)
        if kind=='workspace':
            time.sleep(.2)
            checkpoint(args.samples)
        read()
        result[kind] = dict(ms=stats([e[2]/1000 for e in entries]),
                            area_px=stats([e[3] for e in entries]),
                            compose_us=stats([e[5] for e in entries]))
        if kind=='workspace':
            mem=[list(map(int,s)) for s in re.findall(SAMPLE,log[start:])]
            result['memory']=mem
        print(kind,result[kind],flush=True)
    read()
    memory=[list(map(int,s)) for s in re.findall(SAMPLE,log)]
    if len(memory)<2 or min(m[1] for m in samples)<(2 if args.p12 else 3):
        raise RuntimeError('Incomplete process samples')
    result['checkpoints']=checkpoints
    if len(checkpoints)>=4:
        # Strict plateau: every contributing process unchanged in the last
        # four observations, equally spaced at 50-switch intervals for 500.
        result['plateau']=all(c['processes']==checkpoints[-1]['processes'] for c in checkpoints[-4:])
    result['peak_heap']=max(s[3] for s in memory)
    result['peak_shm']=max(s[4] for s in memory)
    (args.output/'raw.json').write_text(json.dumps(raw))
    (args.output/'metrics.json').write_text(json.dumps(result,indent=2))
    print('PASS',result)


if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source',type=Path,default=PORT.parent)
    p.add_argument('--root',type=Path)
    p.add_argument('--kernel',type=Path,default=PORT/'kernel/kernel8.img')
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--hvf',action='store_true')
    p.add_argument('--p12',action='store_true')
    p.add_argument('--workspace-only',action='store_true',
                   help='skip overlays, crash and activation; sample per-process bytes every 50 switches')
    p.add_argument('--samples',type=int,default=100)
    p.add_argument('--idle',type=int,default=8)
    p.add_argument('--timeout',type=int,default=10)
    args=p.parse_args()
    if args.samples<2 or args.samples%2 or args.idle<2:
        p.error('Require positive even samples and at least 2 idle seconds')
    args.output.mkdir(parents=True,exist_ok=True)
    args.root=args.root or args.source/'porting.qemu/system/build_aarch64_wayland'
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        build(args,work)
        try:
            boot(args,work,exercise)
        except Exception as e:
            (args.output/'metrics.json').write_text(json.dumps({'failures':1, 'error':str(e)}))
            raise
