"""Type a note in Gallery Storage, reboot the same disk, verify text and count."""
import argparse
from pathlib import Path
import re
import subprocess
import time
from test_nsh_gallery import image, machine, qmp, click, wait_for


def prepare(res):
    (res.parents[2]/"home/sys").mkdir(exist_ok=True)
    with (res / "runtime.js").open("a") as out:
        out.write("""
globalThis.galleryDemo="Storage";
globalThis.inspectGalleryFrame=nodes=>{
  const note=nodes.find(n=>n.type==="Input" && n.props.accessibilityLabel==="Note");
  if(note)nativeLog("NSH_NOTE "+note.value);
};
""")


def run(args):
    work = args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    disk = image(work, prepare)
    # mke2fs -d copies the host developer UID. The guest session runs as sys.
    for key,value in [("uid","1"),("gid","1"),("mode","040700")]:
        subprocess.run(["debugfs","-w","-R",f"set_inode_field /home/sys {key} {value}",disk],check=True)
    for count in [1,2]:
        log = work / f"boot-{count}.log"
        cmd = machine(disk, log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
            try:
                qmp(proc, "qmp_capabilities")
                deadline=time.monotonic()+90
                wait_for(proc, log, "NSH_GALLERY_READY", deadline)
                wait_for(proc, log, f'setItem("launches", "{count}")', deadline)
                if count==1:
                    time.sleep(.5)
                    x,y = re.findall(r"(\d+),(\d+)=Note\b", log.read_text(errors="replace"))[-1]
                    click(proc,740+int(x),367+int(y))
                    for key in "hello":
                        qmp(proc,"input-send-event",events=[
                            {"type":"key","data":{"down":down,"key":{"type":"qcode","data":key}}}
                            for down in (True,False)])
                        time.sleep(.25)
                    wait_for(proc,log,"=Saved",deadline)
                wait_for(proc,log,"NSH_NOTE hello",deadline)
                time.sleep(2)
                text = log.read_text(errors="replace")
                counts = re.findall(r'setItem\("launches", "(\d+)"\)', text)
                assert set(counts)=={str(count)}, counts
                print("NSH_STORAGE_OK",count,flush=True)
            finally:
                if proc.poll() is None:
                    qmp(proc,"quit")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args())
