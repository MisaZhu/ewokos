"""Publish two distant patches through xserverd and compare actual ramfb pixels."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import click, image, machine, qmp, wait_for

APP = """
import {mount, signal, View} from "nsh";
import {Window} from "nsh/desktop";
const step=signal(0);
function Primary(){
  const n=globalThis.regionStep=step();
  return <View style={{flex:1,backgroundColor:"#182032"}}>
    <View accessibilityLabel="A" style={{position:"absolute",left:60,top:60,width:50,height:50,backgroundColor:n%2?"#0000ff":"#ff0000"}}/>
    <View accessibilityLabel="B" style={{position:"absolute",left:820,top:600,width:50,height:50,backgroundColor:n%2?"#ff0000":"#0000ff"}}/>
    <View accessibilityLabel="Keep" style={{position:"absolute",left:440,top:330,width:50,height:50,backgroundColor:"#00ff00"}}/>
    <View accessibilityLabel="Swap" onPress={()=>step.set(n+1)}
      style={{position:"absolute",left:60,top:700,width:120,height:60,backgroundColor:"#fafafa"}}/>
  </View>;
}
mount(()=><Window id="main" renderer="nsh-xwin">{Primary}</Window>);
"""
OBSERVER = """
;(()=>{
  let last=-1, prev={};
  globalThis.inspectGalleryFrame=nodes=>{
    const step=globalThis.regionStep;
    const now=nativeXwinStats(),delta=k=>now[k]-prev[k];
    if(step!==last){
      const [x,y]=nativeDesktop("state",0);
      const points={};
      for(const row of nodes)if(row.props.accessibilityLabel){
        const [l,t,w,h]=row.box;
        points[row.props.accessibilityLabel]=[x+l+w/2,y+t+h/2];
      }
      nativeLog("P7_POINTS "+JSON.stringify(points));
      nativeLog("P7_REGIONS "+JSON.stringify({step,pixels:delta("dirtyPixels"),
        envelope:delta("envelopePixels"),rects:delta("damageRects")}));
      last=step;
    }
    prev=now;
  };
})();
"""


def observe(proc, log, args):
    deadline = time.monotonic()+args.timeout
    records = []
    for step in range(7):
        if step:
            click(proc,*points["Swap"])
        wait_for(proc,log,'P7_REGIONS {"step":'+str(step)+',',deadline)
        text=log.read_text(errors="replace")
        points=json.loads(re.findall(r"P7_POINTS (\{.*?\})",text)[-1])
        row=json.loads(re.findall(r"P7_REGIONS (\{.*?\})",text)[-1])
        if row["step"]!=step or text.count("NSH_PRESS Swap ")!=step:
            raise RuntimeError(f"Bad press or state at {step}")
        ppm=args.output/"frame.ppm"
        red, blue, green="ff0000","0000ff","00ff00"
        expected=[blue,red,green] if step%2 else [red,blue,green]
        for _ in range(16):
            time.sleep(.1)
            qmp(proc,"screendump",filename=str(ppm),format="ppm")
            with ppm.open("rb") as f:
                if f.readline().strip()!=b"P6":
                    raise RuntimeError("Expected RGB pixels")
                w,h=map(int,f.readline().split())
                if f.readline().strip()!=b"255":
                    raise RuntimeError("Expected 8 bit color")
                offset=f.tell()
                colors=[]
                for name in ["A","B","Keep"]:
                    x,y=map(int,points[name])
                    f.seek(offset+(y*w+x)*3)
                    colors.append(f.read(3).hex())
            if colors==expected:
                break
        if colors!=expected:
            raise RuntimeError(f"{step}: got {colors}, expected {expected}")
        ppm.unlink()
        qmp(proc,"screendump",filename=str(args.output/f"{step}.png"),format="png")
        if step:
            if row["pixels"]!=5000 or row["rects"] not in (2,None):
                raise RuntimeError(f"Unexpected widget damage {row}")
            row["colors"]=colors
            records.append(row)
    (args.output/"regions.json").write_text(json.dumps(records,indent=2)+"\n")
    print("P7_REGIONS_OK",records[-1])


def run(args):
    def prepare(res):
        (res/"gallery/App.tsx").write_text(APP)
        with (res/"desktop.js").open("a") as out:
            out.write("\n"+OBSERVER)
    args.output=args.output.resolve()
    args.output.mkdir(parents=True,exist_ok=True)
    log=args.output/"serial.log"
    log.write_text("")
    with tempfile.TemporaryDirectory() as tmp:
        cmd=machine(image(Path(tmp),prepare),log,args)
        if args.hvf:
            cmd[2]=cmd[2].replace("tcg","hvf")
            cmd[4]="host"
        with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("No QMP greeting")
                qmp(proc,"qmp_capabilities")
                observe(proc,log,args)
            finally:
                proc.terminate()


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hvf",action="store_true")
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=60)
    parser.add_argument("--output",type=Path,required=True)
    run(parser.parse_args())
