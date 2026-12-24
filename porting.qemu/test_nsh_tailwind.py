"""Tailwind visible spin cadence after real QMP wheel input, RAMFB trace build."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from nsh_ramfb import Sampler, configure, now
from test_desktop import move, qmp
from test_nsh_gallery import image, machine, wait_for
from test_nsh_gallery_all import NSH

def prepare(res):
    with (res/'runtime.js').open('a') as out:
        out.write('\n;globalThis.sweepPage=["Tailwind","demos/Tailwind"];globalThis.sweepXwin=true;\n')
        for name in ['sweep.js','actions.js']:
            out.write((NSH/'tests'/name).read_text()+'\n')
        out.write("""
;(() => {
  const inspect = inspectGalleryFrame;
  globalThis.inspectGalleryFrame = nodes => {
    inspect(nodes);
    const motion = nodes.filter(n=>n.s.animation>0).map(n=>[n.s.animation,n.visible,n.epoch]);
    nativeLog("TAILWIND_MOTION "+JSON.stringify(motion));
  };
})();
""")

def measure(proc, log, work, args):
    if 'QMP' not in json.loads(proc.stdout.readline()):
        raise RuntimeError('Missing QMP')
    qmp(proc,'qmp_capabilities')
    wait_for(proc, log, 'NSH_ACTION ', time.monotonic()+args.timeout)
    def visible():
        lines = [l.split("TAILWIND_MOTION ")[1] for l in log.read_text(errors='replace').splitlines() if 'TAILWIND_MOTION ' in l]
        return json.loads(lines[-1]) if lines else []
    time.sleep(.5)
    action=json.loads(log.read_text().split('NSH_ACTION ')[1].splitlines()[0])
    from test_nsh_gallery import click
    def ping():
        return next((epoch,b) for k,b,epoch in visible() if k==2 and b[2] and b[3])
    epoch,box=ping()
    click(proc,740+action['x'],367+action['y'])
    wait_for(proc,log,'NSH_RESULT "Pressed 1',time.monotonic()+5)
    time.sleep(.6)
    if ping()!=(epoch,box):
        raise RuntimeError('Press reset an unrelated animation')
    x,y,w,h=box
    sampler=Sampler(proc,work,log,(740+x-12,367+y-12,w+24,h+24))
    sampler.path=args.output/'ping.ramfb.json'
    try:
        time.sleep(.25)
        start=now()
        sampler.events.append((start,'sample'))
        time.sleep(4)
        ping_report=sampler.finish()
    finally:
        sampler.close()
    move(proc,1580,862)
    for i in range(70):
        icons = {k:b for k,b,_ in visible() if min(b[2:])>=16}
        if all(k in icons for k in range(1,5)):
            break
        qmp(proc,'input-send-event',events=[
            {'type':'btn','data':{'button':'wheel-up','down':down}} for down in (True,False)])
        time.sleep(.16)
    else:
        raise RuntimeError('Motion section not visible')
    move(proc,2210,1150)
    time.sleep(.5)
    qmp(proc,'screendump',filename=str(args.output/'motion.png'),format='png')
    x,y,w,h=icons[1]
    sampler=Sampler(proc,work,log,(740+x-12,367+y-12,w+24,h+24))
    try:
        time.sleep(.25)
        start=now()
        sampler.events.append((start,'sample'))
        time.sleep(args.seconds)
        end=now()
        report=sampler.finish()
    finally:
        sampler.close()
    frames=[f for f in sampler.frames if start<=f[0]<end]
    moved=[f for f in frames if f[4]]
    gaps=sorted(b[2]-a[2] for a,b in zip(moved,moved[1:]))
    if not gaps:
        raise RuntimeError('No changing pixels')
    result=dict(ping=ping_report,epoch=epoch,icons=icons,scrolls=i,elapsed_us=end-start,changed=len(moved),
                fps=len(moved)*1e6/(end-start),published=len(frames),
                missed=report['missed'],p95_us=gaps[(len(gaps)*95-1)//100],
                over25ms=sum(g>25000 for g in gaps),max_us=max(gaps))
    (args.output/'summary.json').write_text(json.dumps(result,indent=2))
    print(result)

if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--output',type=Path,required=True)
    p.add_argument('--hvf',action='store_true')
    p.add_argument('--memory',type=int,default=1024)
    p.add_argument('--timeout',type=int,default=90)
    p.add_argument('--seconds',type=int,default=6)
    args=p.parse_args()
    args.ramfb=True
    args.output.mkdir(parents=True,exist_ok=True)
    log=args.output/'serial.log'
    log.write_text('')
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        cmd=machine(image(work,prepare),log,args)
        if args.hvf:
            cmd[2]=cmd[2].replace('tcg','hvf')
            cmd[4]='host'
        configure(cmd,work,log,args)
        with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
            try:
                measure(proc,log,work,args)
            finally:
                proc.terminate()
