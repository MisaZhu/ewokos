"""Check Gallery window, tray and accelerator behavior via virtio QMP inputs."""

import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, click, image, machine, qmp, wait_for

# Observe semantic controls and native window geometry in the test copy.
# The focus probe is a second xserverd window with no keyboard handlers.
OBSERVE = r"""
const install=installDesktop;
globalThis.installDesktop=(modules,api)=>{
  install(modules,api);
  const {Window}=modules["nsh/desktop"];
  let probe;
  globalThis.inspectGalleryFrame=nodes=>{
    const [left,top]=nativeDesktop("state",0);
    for(const n of nodes){
      const name=n.props.accessibilityLabel;
      if(!n.props.onPress || !["Register","Unregister","Open document","Show icon"].includes(name))continue;
      const [x,y,w,h]=n.box;
      nativeLog("DESKTOP_TARGET "+name+" "+Math.round(left+x+w/2)+" "+Math.round(top+y+h/2));
    }
    if(!probe && galleryDemo==="Global shortcut" && nodes.some(n=>n.label==="Registered")){
      probe=Window.open(()=>api.h("View",{style:{flex:1,backgroundColor:"#2769a5"}}),
        {id:"focus-probe",defaultSize:{width:260,height:140},defaultPosition:{x:100,y:250}});
      probe.focus();
    }
    if(probe?.state()?.focused && !Window.get("main").state().focused)nativeLog("DESKTOP_PROBE_FOCUS");
  };
};
const key=globalThis.keyEvent;
globalThis.keyEvent=(v,down,...rest)=>{
  if(down && (v===11 || v===107))nativeLog("DESKTOP_NORMAL_K");
  return key(v,down,...rest);
};
"""


def run(args, demo, label):
    with tempfile.TemporaryDirectory() as tmp:
        def prepare(res):
            if (res/"desktop.js").read_bytes() != (PORT.parent/"system/xwin/apps/nsh/res/desktop.js").read_bytes():
                raise RuntimeError("Stale desktop.js")
            with (res/"desktop.js").open("a") as f:
                f.write("\n;globalThis.galleryDemo="+json.dumps(demo)+";\n"+OBSERVE)

        log = args.output/(demo+".log")
        log.write_text("")
        cmd = machine(image(Path(tmp), prepare), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("tcg", "hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            deadline = time.monotonic()+args.timeout

            def wait(text):
                wait_for(proc, log, text, deadline)

            def coordinates(prefix):
                wait(prefix)
                hits = re.findall(re.escape(prefix)+r" (\d+) (\d+)", log.read_text(errors="replace"))
                return tuple(map(int, hits[-1]))

            def chord():
                qmp(proc, "send-key", keys=[dict(type="qcode", data=k) for k in ("ctrl", "alt", "k")])

            try:
                proc.stdout.readline()
                qmp(proc, "qmp_capabilities")
                wait("NSH_GALLERY_READY")
                click(proc, *coordinates("DESKTOP_TARGET "+label))
                if demo=="Windows":
                    x,y = coordinates("NSH_SURFACE 1 1")
                    wait("2 open")
                    wait("=Export ")
                    # Exercise the document's export button in the second window.
                    dx,dy = re.findall(r"(\d+),(\d+)=Export\b", log.read_text(errors="replace"))[-1]
                    click(proc, x+int(dx), y+int(dy))
                    wait("Exporting")
                elif demo=="Tray":
                    x,y = coordinates("NSH_SURFACE 1 1")
                    click(proc, x+18, y+18)
                    wait("NSH_SURFACE 2 1")
                    wait("Opened from the tray")
                else:
                    wait("DESKTOP_PROBE_FOCUS")
                    chord()
                    wait("NSH_SHORTCUT 107 focused=0")
                    wait("Pressed 1 times")
                    click(proc, *coordinates("DESKTOP_TARGET Unregister"))
                    wait("NSH_PRESS Unregister")
                    time.sleep(0.5)
                    chord()
                    wait("DESKTOP_NORMAL_K")
                    time.sleep(0.5)
                    output = log.read_text(errors="replace")
                    if output.count("NSH_SHORTCUT ")!=1 or "Pressed 2 times" in output:
                        raise RuntimeError("Unexpected accelerator delivery count")
                qmp(proc, "screendump", filename=str((args.output/(demo+".png")).resolve()), format="png")
                print("PASS",demo,flush=True)
            finally:
                proc.terminate()


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=120)
    parser.add_argument("--hvf",action="store_true")
    parser.add_argument("--demo",choices=["Windows","Tray","Global shortcut"])
    args=parser.parse_args()
    args.output.mkdir(exist_ok=True,parents=True)
    for demo,label in [("Windows","Open document"),("Tray","Show icon"),("Global shortcut","Register")]:
        if not args.demo or args.demo==demo:
            run(args,demo,label)
