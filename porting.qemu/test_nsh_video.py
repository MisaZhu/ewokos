"""Exercise the official Video controls and an additional audible AAC fixture."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time
import struct

from test_nsh_gallery import image, machine, qmp, click, wait_for


def run(args, work, audible):
    name = "tone" if audible else "flower"
    log = args.output / (name + ".log")
    log.write_text("")

    def prepare(res):
        with (res / "runtime.js").open("a") as out:
            out.write('\n;globalThis.galleryDemo="Video";\n')
        if audible:
            subprocess.run(["ffmpeg", "-loglevel", "error", "-i", res / "flower.mp4",
                            "-f", "lavfi", "-i", "sine=frequency=440:sample_rate=48000:duration=5",
                            "-map", "0:v", "-map", "1:a", "-c:v", "copy", "-c:a", "aac",
                            "-ac", "2", res / "tone.mp4"], check=True)
            # A second input with audible PCM. Keep the original TSX unchanged.
            with (res / "media.js").open("a") as out:
                out.write("""
const factory=makeMedia;
globalThis.makeMedia=env=>{
  const media=factory(env), player=media.Video;
  media.Video=p=>player({...p,muted:false,src:"/apps/nsh/res/tone.mp4"});
  return media;
};
""")

    cmd = machine(image(work, prepare), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
        cmd[4] = "host"
    wav = args.output / "output.wav"
    if audible:
        cmd[cmd.index("none,id=snd")] = f"wav,id=snd,path={wav},out.frequency=48000"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            assert "QMP" in json.loads(proc.stdout.readline())
            qmp(proc,"qmp_capabilities")
            deadline=time.monotonic()+args.timeout
            wait_for(proc,log,"NSH_GALLERY_READY",deadline)
            wait_for(proc,log,"NSH_VIDEO ms=0",deadline)
            text=lambda: log.read_text(errors="replace")
            assert "NSH_MEDIA video=h264 size=960x540 audio=aac" in text()
            def press(button):
                x,y=re.findall(r"(\d+),(\d+)="+button+r"\b",text())[-1]
                click(proc,740+int(x),367+int(y))
            def snap(key):
                qmp(proc,"screendump",filename=str(args.output / f"{name}-{key}.png"),format="png")
            time.sleep(1)
            snap("initial")
            press("Play")
            while time.monotonic()<deadline and proc.poll() is None:
                if re.search(r"=Pause\b",text()):
                    break
                time.sleep(.2)
            else:
                raise RuntimeError("Missing guest Pause button")
            wait_for(proc,log,"=0:01",deadline)
            snap("playing")
            press("Pause")
            wait_for(proc,log,"NSH_PRESS Pause",deadline)
            time.sleep(.5)
            times=lambda: re.findall(r"NSH_VIDEO ms=(\d+) pts=(\d+)",text())
            previous=times()[-1]
            time.sleep(.5)
            assert previous==times()[-1] and int(previous[1])>=900
            press("Restart")
            time.sleep(.5)
            assert times()[-1]==("0","0"),times()[-2:]
            assert "NSH_PCM" in text() and "NSH_UNAVAILABLE" not in text()
            assert bool(re.search(r"sent=[1-9]\d* peak=[1-9]",text()))==audible
            print(name,"NSH_VIDEO_OK",previous,flush=True)
        finally:
            if proc.poll() is None:
                qmp(proc,"quit")
    if audible:
        # Some QEMU WAV builds leave streaming RIFF length fields zero.
        raw=wav.read_bytes()
        assert raw[:4]==b"RIFF" and raw[8:12]==b"WAVE" and raw[36:40]==b"data"
        assert struct.unpack_from("<HHI",raw,20)==(1,2,48000)
        samples=[v[0] for v in struct.iter_unpack("<hh",raw[44:])]
        peaks=max(abs(x) for x in samples)
        assert peaks>100 and sum(abs(x)>100 for x in samples)>12000
        # Positive zero crossings inside uninterrupted audio blocks.
        tones=0
        for start in range(0,len(samples)-4800,4800):
            window=samples[start:start+4800]
            tones+=40<=sum(a<=0<b for a,b in zip(window,window[1:]))<=48
        assert tones>2,tones
        print("NSH_AUDIO_OK",len(samples),peaks,tones,flush=True)


if __name__=="__main__":
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output",type=Path,required=True)
    parser.add_argument("--memory",type=int,default=1024)
    parser.add_argument("--timeout",type=int,default=180)
    parser.add_argument("--hvf",action="store_true")
    args=parser.parse_args()
    args.output=args.output.resolve()
    args.output.mkdir(exist_ok=True,parents=True)
    for audible in [False,True]:
        with tempfile.TemporaryDirectory() as tmp:
            run(args,Path(tmp),audible)
