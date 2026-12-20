"""Press official Gallery cue buttons, verify full writes and QEMU sound output."""
import argparse
from pathlib import Path
import re
import struct
import subprocess
import time
import wave

from test_nsh_gallery import image, machine, qmp, click, wait_for


def prepare(res):
    with (res / "runtime.js").open("a") as out:
        out.write('\n;globalThis.galleryDemo="Sound";\n')


def run(args):
    work = args.output.resolve()
    work.mkdir(parents=True, exist_ok=True)
    log, wav = work / "serial.log", work / "output.wav"
    cmd = machine(image(work, prepare), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
        cmd[4] = "host"
    cmd[cmd.index("none,id=snd")] = f"wav,id=snd,path={wav},out.frequency=48000"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            qmp(proc, "qmp_capabilities")
            wait_for(proc, log, "NSH_GALLERY_READY", time.monotonic()+90)
            time.sleep(1)
            for name in ["tap","select","toggle","open","close","success",
                         "warning","error","ready","attention"]:
                text = log.read_text(errors="replace")
                x,y = re.findall(r"(\d+),(\d+)=Play "+name+r"\b", text)[-1]
                click(proc, 740+int(x), 367+int(y))
                marker = f"NSH_SOUND name={name}.wav "
                wait_for(proc, log, marker, time.monotonic()+10)
                output = log.read_text(errors="replace")[len(text):]
                frames, written, peak = map(int, re.findall(
                    marker+r"frames=(\d+) written=(\d+) peak=(\d+)", output)[-1])
                with wave.open(str(work / f"rootfs/apps/nsh/res/gallery/sounds/{name}.wav")) as f:
                    assert f.getnframes() == frames
                    pcm = f.readframes(frames)
                    assert peak == int(max(abs(x) for x, in struct.iter_unpack("<h", pcm))*.6)
                assert written == frames*4 and peak>0
                print(name,frames,written,peak)
            time.sleep(1)
        finally:
            if proc.poll() is None:
                qmp(proc, "quit")
    raw = wav.read_bytes()
    assert raw[:4] == b"RIFF" and struct.unpack_from("<HHI",raw,20)==(1,2,48000)
    active = sum(abs(x)>100 for x,y in struct.iter_unpack("<hh",raw[44:]))
    assert active>1000
    print("NSH_SOUND_OK",active)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--output", type=Path, required=True)
    run(parser.parse_args())
