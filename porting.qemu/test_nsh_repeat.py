"""Repeated input to published ramfb content. Requires diagnostic NSH_MAILBOX."""
import argparse
import json
import math
from pathlib import Path
import re
import statistics
import subprocess
import tempfile
import time

import nsh_ramfb
from test_desktop import qmp, controls, move, button
from test_nsh_gallery import image, machine, wait_for
from test_nsh_gallery_all import NSH
import test_xprocs_nsh as xp


def prepare(res):
    with (res/"runtime.js").open("a") as out:
        out.write('\n;globalThis.sweepPage=["Switch","demos/Controls"];globalThis.sweepXwin=true;\n')
        for script in ["sweep.js","actions.js"]:
            out.write((NSH/"tests"/script).read_text()+"\n")


def click(proc):
    button(proc,True)
    button(proc,False)


def measure(proc, work, log, args, app):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP")
    qmp(proc,"qmp_capabilities")
    deadline=time.monotonic()+args.timeout
    if app=="switch":
        wait_for(proc,log,"NSH_GALLERY_READY",deadline)
        action=json.loads(log.read_text(errors="replace").split("NSH_ACTION ")[1].splitlines()[0])
        assert action["target"]=="Notifications"
        point=740+action["x"],367+action["y"]
        bounds=(1030,point[1]-19,355,38)
    else:
        wait_for(proc,log,"nsh: loaded /apps/xprocs/res/App.tsx",deadline)
        move(proc,2370,1150)
        path=work/"frame.ppm"
        while time.monotonic()<deadline:
            qmp(proc,"screendump",filename=str(path),format="ppm")
            title=controls(path.read_bytes().split(b"\n",3)[3])
            if title:
                break
            time.sleep(.2)
        else:
            raise RuntimeError("No xprocs")
        left,top=title[0]-49,title[1]+19
        time.sleep(3.0)
        for x,y in [(850,33),(575,274)]:
            move(proc,left+2*x,top+2*y)
            click(proc)
        point=(left+680,top+548)
        bounds=(left+625,top+605,120,490)
    move(proc,*point)
    sampler=nsh_ramfb.Sampler(proc,work,log,bounds)
    time.sleep(.3)
    steps=[]
    try:
        for i in range(args.repeats+2):
            button(proc,True)
            before=sampler.frames[-1][5]
            button(proc,False)
            release,kind=sampler.events[-1]
            assert kind=="left-"
            frames=[f for f in sampler.frames if f[0]>=release]
            if not frames or frames[-1][5]==before:
                raise RuntimeError(f"No visible response {i}")
            target=frames[-1][5]
            if i>=2 and steps[i-2]["crc"]!=target:
                raise RuntimeError(f"Non-reversible content {i}")
            shown=next(f for f in frames if f[5]==target)
            if any(f[5]!=target for f in frames if f[0]>=shown[0]):
                raise RuntimeError(f"Unstable result {i}")
            steps.append(dict(release_us=release,seq=shown[1],crc=target,delay_us=shown[0]-release))
    finally:
        sampler.finish()
    if app=="switch":
        actual=re.findall(r"NSH_SWITCH checked=(\d)",log.read_text(errors="replace"))
        if actual!=[str(i%2) for i in range(len(steps))]:
            raise RuntimeError(actual)
    else:
        move(proc,title[0]-28,title[1])
        click(proc)
        until=time.monotonic()+12
        while "XPROCS_DONE" not in log.read_text(errors="replace"):
            if time.monotonic()>until:
                raise RuntimeError("Missing xprocs trace")
            time.sleep(.1)
        entries=[json.loads(line.split("XPROCS_FRAME ")[1]) for line in log.read_text().splitlines()
                 if "XPROCS_FRAME " in line]
        paused=[e for e in entries if "Paused" in e["labels"]]
        pids=sorted(row[0] for row in paused[0]["rows"])
        count=len(paused[0]["pids"])
        if count<3 or len(paused)!=len(steps)+2:
            raise RuntimeError([r["pids"] for r in paused])
        for i,row in enumerate(paused[2:]):
            expected=(pids if i%2 else pids[::-1])[:count]
            if row["pids"]!=expected or not row["widget"]["bound"]:
                raise RuntimeError((i,row["pids"],expected))
    samples=sorted(step["delay_us"] for step in steps[2:])
    report=dict(app=app,n=len(samples),median_us=statistics.median(samples),
                p95_us=samples[math.ceil(.95*len(samples))-1],max_us=max(samples))
    print(report,flush=True)
    log.with_suffix(".json").write_text(json.dumps(dict(report,warmups=steps[:2],samples=steps[2:]),indent=2))


def run(args,app):
    with tempfile.TemporaryDirectory() as tmp:
        work=Path(tmp)
        log=args.output/(app+".log")
        log.write_text("")
        cmd=machine(image(work,prepare) if app=="switch" else xp.image(work,False),log,args)
        if args.hvf:
            cmd[2]=cmd[2].replace("tcg","hvf")
            cmd[4]="host"
        nsh_ramfb.configure(cmd,work,log,args)
        with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
            try:
                measure(proc,work,log,args,app)
            finally:
                if hasattr(proc,"ramfb"):
                    proc.ramfb.close()
                proc.terminate()


if __name__=="__main__":
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument("--hvf",action="store_true")
    p.add_argument("--memory",type=int,default=1024)
    p.add_argument("--timeout",type=int,default=90)
    p.add_argument("--output",type=Path,required=True)
    p.add_argument("--apps",nargs="+",choices=["switch","xprocs"],default=["switch","xprocs"])
    p.add_argument("--repeats",type=int,default=20)
    args=p.parse_args()
    args.ramfb=True
    args.output.mkdir(parents=True,exist_ok=True)
    for app in args.apps:
        run(args,app)
