"""Exercise /apps/xprocs/xprocs on the 2560x1440 HiDPI Misa desktop.

Build virt with NSH=yes. The guest runs the installed launcher, TSX and
native sampler. Only the temporary runtime gets a read-only frame observer.
Use --output DIR to save the screenshots and serial log.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, button, click, controls, move, pixel, qmp
from test_nsh_gallery import machine, wait_for

# NSH enables its existing render-tree inspector when nativeLog is present.
# Save visible labels and real kernel snapshot IDs to guest RAM. session runs
# cat only *after* a normal close, so it cannot affect samples during the test.
OBSERVER = r"""
;(() => {
  let sample=0, data, last, history="";
  const read=globalThis.nativeProcessSnapshot;
  globalThis.nativeProcessSnapshot=()=>{
    data=read();
    ++sample;
    return data;
  };
  globalThis.nativeLog=()=>{};
  globalThis.inspectGalleryFrame=nodes=>{
    if(!data)return;
    const visible=nodes.filter(n=>n.label && n.visible[2]>0 && n.visible[3]>0);
    const labels=visible.map(n=>n.label);
    const pids=visible.filter(n=>n.box[0]>550 && n.box[0]<620 &&
        n.box[1]>560 && /^\d+$/.test(n.label)).map(n=>Number(n.label));
    const state={sample,pids,labels,cpu:data.cpu,ram:data.memUsed,total:data.memTotal,
        cores:data.cores.length,rows:data.processes.map(p=>[p.pid,p.name,p.core])};
    const line=JSON.stringify(state).replace(/[^\x20-\x7e]/g,
        c=>"\\u"+c.charCodeAt(0).toString(16).padStart(4,"0"));
    if(last===line || history.length>150000)return;
    last=line;
    history+="XPROCS_FRAME "+line+"\n";
    const text=history+"XPROCS_DONE\n";
    const b=new Uint8Array(text.length);
    for(let i=0;i<text.length;i++)b[i]=text.charCodeAt(i);
    nativeStandard("writeFile","/tmp/nsh/xprocs",b.buffer);
  };
})();
"""


def image(work, layout):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    for file in ["xprocs/res/App.tsx", "nsh/res/runtime.js"]:
        if (root / "apps" / file).read_bytes() != (PORT.parent / "system/xwin/apps" / file).read_bytes():
            raise RuntimeError(f"Rebuild with NSH=yes to update {file}")
    if not layout:
        with (root / "apps/nsh/res/runtime.js").open("a") as js:
            js.write(OBSERVER)
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    dump = '' if layout else ' "/bin/cat /tmp/nsh/xprocs"'
    init.write_text(profile.replace(session, "") + "\n@/bin/sleep 3\n"
                    f"@/bin/session -t /dev/tty0 /apps/xprocs/xprocs{dump}\n")
    disk = work / "xprocs.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def check_states(log):
    frames = [json.loads(s.split("XPROCS_FRAME ", 1)[1]) for s in log.read_text().splitlines()
              if "XPROCS_FRAME " in s]
    if not frames:
        raise RuntimeError("No process snapshots")
    for f in frames:
        if not (f["cores"] == 4 and 0 <= f["cpu"] <= 100 and 0 < f["ram"] <= f["total"]
                and {"xprocs", "xserverd"}.issubset(name for _, name, _ in f["rows"])):
            raise RuntimeError("Invalid native system data")
    paused = [f for f in frames if "已暂停" in f["labels"]]
    if not paused or paused[0]["sample"] < 2 or len({f["sample"] for f in paused}) != 1:
        raise RuntimeError("Pause did not freeze a live sample")
    rows = paused[0]["rows"]
    pids = sorted(pid for pid, _, _ in rows)
    core = sorted(pid for pid, _, core_id in rows if core_id == 0)
    server = [pid for pid, name, _ in rows if name == "xserverd"]
    count = len(paused[0]["pids"])
    if len(server) != 1 or count < 3 or len(pids) <= count:
        raise RuntimeError("Missing rows, xserverd or second page")

    def details(f):
        return any("/drivers/xserverd" in s for s in f["labels"])

    pending = iter(paused)

    def expect(action, expected, predicate=lambda f: True):
        for f in pending:
            if f["pids"] == expected and predicate(f):
                print(action, expected)
                return
        raise RuntimeError(f"{action}: missing expected visible PID list {expected}")

    expect("descending", pids[::-1][:count])
    expect("ascending", pids[:count])
    expect("next page", pids[count:count*2])
    expect("previous page", pids[:count])
    expect("core 0", core[:count], lambda f: any("核心 0" in t for t in f["labels"]))
    expect("all cores", pids[:count])
    expect("search", server, lambda f: f["labels"][0] == "xserverd")
    expect("selection", server, details)
    expect("dismiss", server, lambda f: not details(f))
    expect("clear", pids[:count])

    history = [f for f in frames if "回看" in f["labels"]]
    stamps = {s for f in history for s in f["labels"] if s.startswith("回看 ") and ":" in s}
    if (len(stamps) < 2 or history[0]["sample"] <= paused[-1]["sample"]
            or frames[-1]["sample"] <= history[-1]["sample"]):
        raise RuntimeError("History navigation or return to live sampling failed")
    print("XPROCS_OK", frames[-1]["sample"], "samples,", len(rows), "processes, history", sorted(stamps))


def exercise(proc, work, out, args):
    log = out / "serial.log"
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic()+args.timeout
    wait_for(proc, log, "nsh: loaded /apps/xprocs/res/App.tsx", deadline)

    def frame():
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != W*H*3:
            raise RuntimeError("Expected 2560x1440 guest display")
        return data

    move(proc, 2370, 1150)
    while time.monotonic() < deadline:
        title = controls(frame())
        if title:
            break
        time.sleep(.2)
    else:
        raise RuntimeError("No xprocs window")
    # Misa's middle title button is 49 px from the client left edge.
    left, top = title[0]-49, title[1]+19

    def tap(x, y):
        move(proc, left+2*x, top+2*y)
        button(proc, True)
        button(proc, False)
        move(proc, 2370, 1150)

    def shot(name):
        time.sleep(.3)
        data = frame()
        qmp(proc, "screendump", filename=str(out / (name+".png")), format="png")
        print(name, flush=True)
        return b"".join(data[3*(W*y+left+44):3*(W*y+left+1796)]
                        for y in range(top+132, top+1110))

    if args.layout:
        time.sleep(3)
        shot("window")
        click(proc, (title[0]+28, title[1]))
        time.sleep(1)
        shot("maximized")
        enlarged = controls(frame())
        if not enlarged or enlarged[0] >= 80:
            raise RuntimeError("Maximize failed")
        click(proc, (enlarged[0]+28, enlarged[1]))
        time.sleep(1)
        shot("restored")
        if controls(frame()) != title:
            raise RuntimeError("Window did not return to its original location")
        move(proc, left+1836, top+1201)
        button(proc, True)
        move(proc, left+1550, top+1000)
        move(proc, left+1196, top+796)
        button(proc, False)
        move(proc, 2370, 1150)
        time.sleep(1)
        shot("narrow")
        data = frame()
        # The compact cards sit side by side above the condensed table.
        # Check both colors, the last column, and the new client edges.
        paper = b"\xf3\xf8\xf6"
        if (pixel(data, left+100, top+166) != b"\x12\x4c\x43" or
                pixel(data, left+800, top+166) != b"\xeb\xe9\xfd" or
                pixel(data, left+1150, top+406) != b"\xff\xff\xff" or
                pixel(data, left+1190, top+400) != paper or
                pixel(data, left+600, top+790) != paper or
                pixel(data, left+1210, top+400) == paper or
                pixel(data, left+600, top+810) == paper):
            raise RuntimeError("Narrow layout missing")
        print("XPROCS_LAYOUT_OK")
        return

    first = shot("01-open")
    time.sleep(2.3)
    if shot("02-live") == first:
        raise RuntimeError("Dashboard never updated")
    tap(850, 33)
    paused = shot("03-paused")
    time.sleep(2.3)
    if shot("04-still") != paused:
        raise RuntimeError("Dashboard changed while paused")
    for name, x, y in [
        ("05-pid-desc", 340, 274), ("06-pid-asc", 340, 274),
        ("07-next", 870, 580), ("08-prev", 820, 580),
        ("09-core", 145, 221), ("10-all", 54, 221),
    ]:
        tap(x, y)
        shot(name)
    tap(640, 33)
    for c in "xserverd":
        qmp(proc, "send-key", keys=[{"type":"qcode", "data":c}], **{"hold-time":40})
        time.sleep(.18)
    shot("11-search")
    tap(110, 312)
    shot("12-detail")
    tap(110, 312)
    shot("13-dismiss")
    tap(778, 33)
    shot("14-cleared")
    tap(850, 33)
    time.sleep(2.2)
    shot("15-resumed")
    tap(195, 128)
    past = shot("16-history")
    tap(527, 128)
    if shot("17-recent") == past:
        raise RuntimeError("History cursor did not move")
    tap(852, 32)
    time.sleep(1.4)
    shot("18-now")
    move(proc, title[0]-28, title[1])
    button(proc, True)
    button(proc, False)
    while "XPROCS_DONE" not in log.read_text(errors="replace"):
        if proc.poll() is not None or time.monotonic() >= deadline:
            raise RuntimeError("Missing guest render trace")
        time.sleep(.2)
    check_states(log)


def run(args, work):
    out = (args.output or work).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log = out / "serial.log"
    log.write_text("")
    cmd = machine(image(work, args.layout), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("tcg", "hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, work, out, args)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--timeout", type=int, default=140)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--layout", action="store_true", help="Run uninstrumented window resize tests")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path)
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
