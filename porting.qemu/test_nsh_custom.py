"""Boot an ordinary standalone TSX entry. Observe real pixels without test hooks."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time
from test_nsh_gallery import image, machine, qmp, wait_for

ENTRY = "/apps/sample/main.tsx"
APP = """
import {mount, View, Text, signal, WebView, Shader} from "nsh";
import {Window} from "nsh/desktop";
import {HoverCard} from "nsh/base";
import {ink} from "./colors";

const timer=signal(false), received=signal(false), hover=signal(false), dropped=signal(false);
setTimeout(()=>timer.set(true), 350);
const source = `fn shade(uv: vec2f) -> vec4f {
  return vec4f(fract(nsh.time), 0.0, 1.0, 1.0);
}`;
const page = `<!doctype html><html><head><style>body{background:#1563a7}</style></head>
<body>Native Shell is running in a standalone WebView with its own scripts.<script>window.nsh.postMessage("alive")</script></body></html>`;
function App(){
  return <View style={{flex:1,backgroundColor:"#ffffff"}}>
    <View style={{height:50,backgroundColor:timer()?ink:"#ff0000"}}/>
    <View style={{height:50,backgroundColor:received()?"#629701":"#ff0000"}}/>
    <Shader style={{height:70,width:300}} source={source}/>
    <WebView html={page} style={{height:90,width:300}} onMessage={({data})=>received.set(data==="alive")}/>
    <HoverCard openDelay={120} onOpenChange={({open})=>{if(open)hover.set(true)}}
      trigger={<View style={{height:60,width:240,backgroundColor:"#8259c1"}}/>}>
      <Text>Pointer detected</Text>
    </HoverCard>
    <View style={{height:50,backgroundColor:hover()?"#108280":"#ff0000"}}/>
    <View style={{flexDirection:"row"}}>
      <View dragValue="sample" style={{width:150,height:100,backgroundColor:"#bb7731"}}/>
      <View onDrop={({value})=>dropped.set(value==="sample")} style={{width:150,height:100,backgroundColor:dropped()?"#661d97":"#ff0000"}}/>
    </View>
  </View>;
}
mount(()=><Window id="main">{App}</Window>);
"""


def prepare(res):
    app = res.parents[1]/"sample"
    app.mkdir()
    (app/"main.tsx").write_text(APP)
    (app/"colors.ts").write_text('export const ink="#367944";')


def run(args, work):
    args.output.mkdir(exist_ok=True,parents=True)
    log = args.output/"custom.log"
    log.write_text("")
    cmd = machine(image(work,prepare,entry=ENTRY),log,args)
    if args.hvf:
        cmd[2] = cmd[2].replace("accel=tcg","accel=hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
        def shot(name):
            path = work/"frame.ppm"
            qmp(proc,"screendump",filename=str(path),format="ppm")
            pixels = path.read_bytes().split(b"\n",3)[3]
            qmp(proc,"screendump",filename=str((args.output/(name+".png")).resolve()),format="png")
            return pixels

        def move(x,y):
            qmp(proc,"input-send-event",events=[
                {"type":"abs","data":{"axis":axis,"value":round(pos*32767/size)}}
                for axis,pos,size in (("x",1040+x,2560),("y",472+y,1440))])
            time.sleep(.25)

        def button(down):
            qmp(proc,"input-send-event",events=[{"type":"btn","data":{"button":"left","down":down}}])
            time.sleep(.25)

        def color(frame,x,y):
            start = ((472+y)*2560+1040+x)*3
            return frame[start:start+3].hex()

        try:
            proc.stdout.readline()
            qmp(proc,"qmp_capabilities")
            wait_for(proc,log,"nsh: loaded "+ENTRY,time.monotonic()+args.timeout)
            time.sleep(2)
            first = shot("initial")
            time.sleep(.35)
            second = shot("animated")
            samples = [color(second,80,y) for y in (25,75,130,215,290,340,410)]
            print("Initial samples", samples, flush=True)
            # The text covers part of the CSS background.
            blue = sum(color(second,x,y)=="1563a7" for x in range(2,300,5) for y in range(172,260,5))
            if samples[:2]!=["367944","629701"] or blue<500:
                raise RuntimeError("Timeout, DOM message or WebView painting failed")
            if not samples[2].endswith("00ff") or samples[2]==color(first,80,130):
                raise RuntimeError("Animated WGSL did not advance")
            if samples[5]!="ff0000" or color(second,170,410)!="ff0000":
                raise RuntimeError("Unexpected initial pointer state")
            move(80,290)
            time.sleep(.6)
            move(80,410)
            button(True)
            for x in (105,130,155,185,210):
                move(x,410)
            button(False)
            time.sleep(.5)
            final = shot("dropped")
            if color(final,80,340)!="108280" or color(final,170,410)!="661d97":
                raise RuntimeError("Hover or drop callback missing")
            print("PASS standalone TSX timer, WebView, animated WGSL, hover and drag/drop")
        finally:
            proc.terminate()


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=90)
    parser.add_argument("--hvf",action="store_true")
    with tempfile.TemporaryDirectory() as d:
        run(parser.parse_args(), Path(d))
