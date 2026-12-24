"""Drive the official Gallery TCP and WebSocket buttons with isolated guest peers."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time
from test_nsh_gallery import PORT, image, machine, qmp, wait_for

# Test copy only. Invoke the official card handlers, without replacing the
# standard APIs. Check their rendered result strings as well as server logs.
DRIVER = r"""
globalThis.galleryDemo = "Standard APIs";
const savedStandard=globalThis.nativeStandard;
globalThis.nativeStandard=(op,...args)=>{
  nativeLog("NSH_BEGIN "+op);
  try{return savedStandard(op,...args);}finally{nativeLog("NSH_END "+op);}
};
(() => {
  let stage=0;
  globalThis.inspectGalleryFrame=nodes=>{
    const labels=nodes.map(n=>n.label).filter(Boolean).join(" ");
    const press=label=>{
      const button=nodes.find(n=>n.props.onPress && n.props.accessibilityLabel===label);
      if(!button)return;
      stage++;
      nativeLog("NSH_LOOP_PRESS "+label);
      setTimeout(()=>button.props.onPress(),50);
    };
    const cases=[
      ["Utilities","TmF0aXZlIFNoZWxs","matches original path","Global Buffer: 4e5348","Gzip:"],
      ["Environment","Process: ewokos / arm64","Data: /tmp/nsh","Module:"],
      ["Files","Hello from NSH","Renamed: true; removed: true","Expected EINVAL"],
      ["Processes","run: 0 Native Shell","Hello through stdin","spawn: pid:"],
      ["Request host exit","Exit request blocked by Gallery policy"],
      ["TCP","Hello TCP"],
      ["WebSockets","Module: Hello module","Global: Hello global",
       "Module bytes: 0,127,255","Global bytes: 0,127,255"]
    ];
    if(stage>cases.length)return;
    if(stage && !cases[stage-1].slice(1).every(text=>labels.includes(text)))return;
    if(stage===cases.length){
      stage++;
      nativeLog("NSH_LOOPBACK_OK");
    }else press("Run "+cases[stage][0]);
  };
})();
"""


def run(args,work):
    def prepare(res):
        root=res.parents[2]
        if (res/"standard.js").read_bytes()!=(PORT.parent/"system/xwin/apps/nsh/res/standard.js").read_bytes():
            raise RuntimeError("Stale Standard APIs, rebuild the X image with NSH=yes")
        build=PORT.parent/"system/build_aarch64/virt"
        obj=work/"echo.o"
        subprocess.run(["aarch64-none-elf-gcc","-O2","-c","-I"+str(build/"include"),
            "-I"+str(build/"include/wolfssl"),"-DWOLFSSL_USER_SETTINGS",
            PORT/"nsh_echo.c","-o",obj],check=True)
        subprocess.run(["aarch64-none-elf-ld","-Ttext=100",obj,"-o",root/"bin/nsh-echo",
            "-L"+str(build/"lib"),"-lwolfssl","-lsocket","--start-group",
            "-lewoksys","-lc","-lgloss","-lopenlibm","--end-group"],check=True)
        init=root/"etc/init.rd"
        net="/drivers/netd /dev/net0 /dev/eth0"
        if net not in init.read_text():
            raise RuntimeError("Expected virt netd")
        init.write_text(init.read_text().replace(net,net+" 192.0.2.2 255.255.255.0 192.0.2.1")+
            "\n@/bin/bgrun /bin/nsh-echo tcp\n@/bin/bgrun /bin/nsh-echo ws\n")
        with (res/"runtime.js").open("a") as f:
            f.write("\n;"+DRIVER)

    args.output.mkdir(exist_ok=True,parents=True)
    log=args.output/"loopback.log"
    log.write_text("")
    cmd=machine(image(work,prepare),log,args)
    # The single endpoint hub has no host interface, forwarding or user network.
    cmd+=["-netdev","hubport,id=local,hubid=7","-device","virtio-net-device,netdev=local"]
    with subprocess.Popen(cmd,text=True,stdin=subprocess.PIPE,stdout=subprocess.PIPE) as proc:
        try:
            proc.stdout.readline()
            qmp(proc,"qmp_capabilities")
            end=time.monotonic()+args.timeout
            for marker in ["NSH_PEER_READY 9876","NSH_PEER_READY 9877","NSH_PEER_OK 9876 0",
                           "NSH_PEER_OK 9877 0","NSH_PEER_OK 9877 1","NSH_LOOPBACK_OK"]:
                wait_for(proc,log,marker,end)
                print(marker,flush=True)
            time.sleep(1)
        finally:
            if proc.poll() is None:
                qmp(proc,"screendump",filename=str((args.output/"loopback.png").resolve()),format="png")
                proc.terminate()


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=220)
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(),Path(tmp))
