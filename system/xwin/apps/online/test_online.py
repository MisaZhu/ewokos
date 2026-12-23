"""P9 offline UI exercise using local guest assets and silent virtio-snd."""
import argparse
import json
import re
import shutil
import sys
import tempfile
import time
import wave
from pathlib import Path

PORT = Path(__file__).resolve().parents[4] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import click, pixel, qmp, W, H
from test_wayland_native import boot


def exercise(proc, work, _, timeout, *, video=True):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP greeting")
    qmp(proc, "qmp_capabilities")
    end = time.monotonic()+timeout

    def log():
        return (work / "serial.log").read_text(errors="replace")

    def wait(marker, count=1):
        deadline = min(end, time.monotonic()+28)
        while time.monotonic()<deadline and proc.poll() is None:
            data = log()
            if any(s in data for s in ("EWWAYD_REJECT", "SHELL_EXEC_FAIL", "SHELL_FORK_FAIL")):
                raise RuntimeError("Guest failure")
            if data.count(marker)>=count:
                return
            time.sleep(.1)
        raise TimeoutError(marker)

    def image(name):
        time.sleep(.25)
        p = work / "online.ppm"
        qmp(proc, "screendump", filename=str(p), format="ppm")
        qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
        magic, dims, _, data = p.read_bytes().split(b"\n", 3)
        if magic!=b"P6" or dims!=f"{W} {H}".encode():
            raise RuntimeError("Expected default virt display")
        return data

    def key(*keys):
        qmp(proc, "send-key", keys=[{"type":"qcode","data":k} for k in keys], **{"hold-time":55})
        time.sleep(.19)

    def enter(path):
        key("ctrl","l")
        for ch in path:
            key({"/":"slash",".":"dot"}.get(ch,ch))
        key("ret")

    wait("EWWAYD_READY")
    for i, mode in enumerate(("network","browser","media")):
        click(proc, (94,20))
        wait("SHELL_MENU 1",i+1)
        for n in (2,3):
            click(proc, (262,490))
            wait(f"SHELL_PAGE {n}",i+1)
        click(proc, (128,114+54*i))
        wait("ONLINE_READY "+mode)
        x,y,w,h = map(int,re.findall(fr"SHELL_WINDOW {13+i} 1 (\d+) (\d+) (\d+) (\d+)",log())[-1])

        def tap(u,v):
            click(proc, (x+u,y+v))

        if not i:
            tap(w-75,30)
            wait("ONLINE_SCAN 0")
            data = image("network")
            if pixel(data,x+48,y+219)!=bytes.fromhex("ffffff"):
                raise RuntimeError("Missing unavailable adapter state")
        elif i==1:
            enter("/one.htm")
            wait("ONLINE_PAGE 2\n")
            before = image("browser")
            tap(88,188)
            wait("ONLINE_PAGE 1\n")
            after = image("link")
            def blue(data):
                return sum(pixel(data,x+u,y+200)==bytes.fromhex("245fb5") for u in range(38,118))
            if blue(before)<40 or blue(after):
                raise RuntimeError("Link not rendered or followed")
            tap(w-166,30)
            wait("ONLINE_PAGE 2\n",2)
        else:
            enter("/a.wav")
            wait("ONLINE_AUDIO_READY 80000 8000")
            tap(w//2,h-95)
            wait("ONLINE_PLAYING")
            tap(w//2,h-95)
            wait("ONLINE_PAUSED")
            tap(w//2,h-188)
            wait("ONLINE_SEEK")
            data = image("paused")
            if pixel(data,x+85,y+h-190)!=bytes.fromhex("087e76"):
                raise RuntimeError("Progress not displayed")
            tap(w//2,h-95)
            wait("ONLINE_PLAYING",2)
            wait("ONLINE_FINISHED")
            if video:
                enter("/flower.mp4")
                wait("ONLINE_VIDEO_READY 960 540")
                first = image("movie")
                tap(w//2,h-95)
                wait("ONLINE_VIDEO_PLAY")
                tap(w//2,h-95)
                wait("ONLINE_VIDEO_PAUSE")
                tap(w//2,h-188)
                wait("ONLINE_SEEK",2)
                second = image("movie-seek")
                def sample(data):
                    return [pixel(data,x+u,y+v) for u in range(236,484,4) for v in range(165,305,4)]
                a,b = sample(first),sample(second)
                if min(len(set(a)),len(set(b)))<100 or sum(i!=j for i,j in zip(a,b))<500:
                    raise RuntimeError("Missing or unchanged MP4 preview")
                tap(w//2,h-95)
                wait("ONLINE_VIDEO_END")
                print("PASS MP4 mute, pause, seek, play",flush=True)
        tap(w-12,-12)
        wait("ONLINE_EXIT "+mode+" 0")
        wait(f"SHELL_WINDOW {13+i} 0 ")
        print("PASS",mode,flush=True)


def main():
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root",type=Path,default=PORT/"system/build_aarch64_wayland")
    parser.add_argument("--kernel",type=Path,default=PORT/"kernel/kernel8.img")
    parser.add_argument("--online",type=Path)
    parser.add_argument("--output",type=Path)
    parser.add_argument("--timeout",type=int,default=180)
    parser.add_argument("--hvf",action="store_true")
    parser.add_argument("--wav-only", action="store_true", help="SDK built without FFmpeg")
    args=parser.parse_args()
    args.sound=True
    with tempfile.TemporaryDirectory() as temp:
        work=Path(temp)
        args.root=shutil.copytree(args.root,work/"root")
        if args.online:
            dest=args.root/"apps/online"
            dest.mkdir(exist_ok=True)
            shutil.copy2(args.online,dest/"online")
        (args.root/"one.htm").write_text('<h1>Offline</h1><a href="two.htm">Go forward</a>')
        (args.root/"two.htm").write_text('<h1>Second page</h1>')
        with wave.open(str(args.root/"a.wav"),"wb") as f:
            f.setparams((1,2,8000,0,"NONE",""))
            f.writeframes(b"\x00\x02\x00\xfe"*40000)
        if not args.wav_only:
            shutil.copy2(Path(__file__).resolve().parents[1]/"nsh/res/flower.mp4",args.root/"flower.mp4")
        from functools import partial
        boot(args,work,partial(exercise,video=not args.wav_only))


if __name__=="__main__":
    main()
