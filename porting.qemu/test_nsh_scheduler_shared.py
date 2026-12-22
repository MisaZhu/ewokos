"""Real tablet presses, eight synchronous writes, one or two signal readers.

Requires the temporary NSH binary built via test_nsh_scheduler.py --instrument.
The independent fixture replaces gallery/App.tsx only in the throwaway guest
image. It uses the normal mounted desktop application and xserverd event loop.
"""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import click, image, machine, qmp, wait_for
from test_nsh_scheduler import frames

APP = """
import {mount, signal, Text, View} from "nsh";
import {Window} from "nsh/desktop";

const shared = signal(0);

function Mirror() {
  return <View style={{flex:1, backgroundColor:"#ffffff"}}>
    <Text style={{fontSize:21}}>{"Mirror-" + shared()}</Text>
  </View>;
}

function Primary() {
  if (MULTI && !Window.get("mirror")) {
    Window.open(Mirror, {id:"mirror", defaultSize:{width:260,height:140},
      defaultPosition:{x:100,y:250}});
  }
  const increment = () => {
    const start = shared();
    for(let i=1;i<=8;i++) shared.set(start+i);
  };
  return <View style={{flex:1, padding:40, backgroundColor:"#ffffff"}}>
    <View accessibilityLabel="Increment" onPress={increment}
          style={{height:64,width:220,backgroundColor:"#287bd5"}}>
      <Text style={{fontSize:21,color:"#ffffff"}}>{"Primary-" + shared()}</Text>
    </View>
  </View>;
}
mount(() => <Window id="main">{Primary}</Window>);
"""

OBSERVER = """
globalThis.inspectGalleryFrame=nodes=>{
  const [left,top]=nativeDesktop("state",0);
  for(const n of nodes)if(n.props.accessibilityLabel==="Increment"){
    const [x,y,w,h]=n.box;
    nativeLog("P6_TARGET "+Math.round(left+x+w/2)+" "+Math.round(top+y+h/2));
  }
};
"""


def exercise(proc, log, args, multi):
    deadline = time.monotonic()+args.timeout
    names = ["Primary", "Mirror"] if multi else ["Primary"]
    for marker in ["NSH_GALLERY_READY", "P6_TARGET "] + [name+"-0" for name in names]:
        wait_for(proc, log, marker, deadline)
    time.sleep(.6)
    records = []
    for i in range(1, args.clicks+1):
        prior = log.read_text(errors="replace")
        x, y = re.findall(r"P6_TARGET (\d+) (\d+)", prior)[-1]
        click(proc, int(x), int(y))
        for window, name in enumerate(names):
            wait_for(proc, log, f"{name}-{i*8}", deadline)
            wait_for(proc, log, f"P6_FRAME {i} {window} ", deadline)
        time.sleep(.65)
        segment = log.read_text(errors="replace")[len(prior):]
        rows = [r for r in frames(segment) if r["seq"] == i]
        if segment.count("NSH_PRESS Increment ") != 1:
            raise RuntimeError(f"Unexpected press count at {i}")
        states = {}
        for window, name in enumerate(names):
            seen = [int(x) for x in re.findall(name+r"-(\d+)", segment)]
            if i*8 not in seen or any(x not in [(i-1)*8, i*8] for x in seen):
                raise RuntimeError(f"Missing final or visible intermediate {name} state {seen}")
            damage = [r for r in rows if r["window"] == window and r["batches"] > r["empty"]]
            if not damage:
                raise RuntimeError(f"{name} has no nonempty widget batch after {i}")
            states[name] = seen
        records.append(dict(step=i, observed=states, frames=rows))
    return records


def run(args, multi):
    name = "shared" if multi else "batch"
    log = args.output/(name+".log")
    log.write_text("")

    def prepare(res):
        (res/"gallery/App.tsx").write_text(APP.replace("MULTI", json.dumps(multi)))
        with (res/"desktop.js").open("a") as out:
            out.write("\n;"+OBSERVER)

    with tempfile.TemporaryDirectory() as tmp:
        cmd = machine(image(Path(tmp), prepare), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("tcg", "hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("Missing QMP greeting")
                qmp(proc, "qmp_capabilities")
                records = exercise(proc, log, args, multi)
            finally:
                proc.terminate()
    rows = [r for item in records for r in item["frames"]]
    expected = len(records)*(2 if multi else 1)
    result = dict(case=name, clicks=len(records), writes=len(records)*8,
                  expected=expected, frames=len(rows), batches=sum(r["batches"] for r in rows),
                  empty=sum(r["empty"] for r in rows))
    (args.output/(name+".json")).write_text(json.dumps(dict(summary=result, clicks=records), indent=2)+"\n")
    print("P6_SIGNAL_OK", json.dumps(result), flush=True)
    return result["frames"] == result["batches"] == expected and not result["empty"]


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--clicks", type=int, default=4)
    parser.add_argument("--timeout", type=int, default=50)
    parser.add_argument("--strict", action="store_true")
    args = parser.parse_args()
    if args.clicks < 2:
        parser.error("Use at least two clicks")
    args.output.mkdir(parents=True, exist_ok=True)
    results = [run(args, multi) for multi in (False, True)]
    if args.strict and not all(results):
        raise SystemExit("Unexpected post-click callback or batch count")
