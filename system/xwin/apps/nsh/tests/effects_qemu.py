"""Verify native motion, transitions and scoped CSS from the actual QEMU framebuffer."""
import argparse
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parents[4] / "porting.qemu"))
from test_nsh_gallery import image, machine, qmp, wait_for

ENTRY = "/apps/effects/Effects.tsx"
LEFT, TOP, WIDTH, HEIGHT = 1040, 472, 480, 640


def inject(res):
    app = res.parents[1] / "effects"
    app.mkdir()
    shutil.copyfile(HERE / "Effects.tsx", app / "Effects.tsx")


def png(pixels):
    def chunk(kind, payload):
        return struct.pack(">I", len(payload)) + kind + payload + struct.pack(">I", zlib.crc32(kind+payload))
    header = struct.pack(">IIBBBBB", WIDTH, HEIGHT, 8, 2, 0, 0, 0)
    scan = b"".join(b"\0"+pixels[i:i+WIDTH*3] for i in range(0, len(pixels), WIDTH*3))
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header) +
            chunk(b"IDAT", zlib.compress(scan, 1)) + chunk(b"IEND", b""))


def color(pixels, x, y):
    pos = (y*WIDTH+x)*3
    return tuple(pixels[pos:pos+3])


def capture(proc, path):
    qmp(proc, "screendump", filename=str(path), format="ppm")
    with path.open("rb") as f:
        if (f.readline().strip(), f.readline().split(), f.readline().strip()) != (b"P6", [b"2560", b"1440"], b"255"):
            raise RuntimeError("Expected a 2560x1440 RGB guest screen")
        f.seek((TOP*2560+LEFT)*3, 1)
        frame = b"".join(f.read(2560*3)[:WIDTH*3] for _ in range(HEIGHT))
        if len(frame) != WIDTH*HEIGHT*3:
            raise RuntimeError("Truncated guest image")
        return frame


def exercise(proc, args, work):
    path = work / "frame.ppm"

    def sequence(name, duration):
        start = time.monotonic()
        frames = []
        while True:
            frame = capture(proc, path)
            elapsed = time.monotonic()-start
            frames.append((round(elapsed*1000), frame))
            (args.output / f"{name}-{len(frames):02}.png").write_bytes(png(frame))
            if elapsed >= duration:
                return frames
            # Vary capture intervals so the square's quarter-turn symmetry
            # cannot lock sampling to an unchanging phase.
            time.sleep((.059, .081, .102)[len(frames) % 3])

    def move(x, y):
        qmp(proc, "input-send-event", events=[
            {"type": "abs", "data": {"axis": axis, "value": round(pos*32767/size)}}
            for axis, pos, size in (("x", LEFT+x, 2560), ("y", TOP+y, 1440))])
        time.sleep(.15)

    move(12, 450)
    time.sleep(1)
    initial = sequence("motion", 2.1)
    move(354, 514)
    for down in (True, False):
        qmp(proc, "input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": down}}])
        if down:
            time.sleep(.12)
    changed = sequence("click", 1.7)
    verify(initial, changed, args.output)


def verify(initial, changed, output):
    def check(condition, description):
        if not condition:
            raise RuntimeError(description)

    def near(actual, expected, tolerance=5):
        return all(abs(x-y) <= tolerance for x,y in zip(actual, expected))

    def shape(frame, center):
        # Mask the violet tile above the caption. The pointer is outside
        # all sampled regions throughout the animation sequence.
        points = [(x, y) for y in range(324, 404) for x in range(center-41, center+41)
                  if color(frame, x, y)[1] < 237]
        if not points:
            return dict(width=0, top=None, area=0, green=245)
        return dict(width=len({x for x, _ in points}), top=points[0][1],
                    area=len(points), green=color(frame, center, 364)[1])

    names = ["spin", "ping", "pulse", "bounce"]
    motion = [dict(ms=ms, **{name: shape(frame, 78+i*108) for i, name in enumerate(names)})
              for ms, frame in initial]
    button = [dict(ms=ms, rgb=color(frame, 75, 507)) for ms, frame in changed]
    frame = initial[-1][1]
    radial = [color(frame, x, y) for x, y in ((128,175), (180,175), (128,227), (76,175), (128,123), (26,175))]
    conic = [color(frame, x, y) for x, y in ((352,100), (439,175), (352,250), (265,175), (351,100))]
    shadow = [color(frame, 82, y) for y in (545,548,552,560)]
    white = sum(color(frame, x, y) == (255,255,255) for x in range(155,325) for y in range(490,530))
    evidence = dict(motion=motion, button=button, radial=radial, conic=conic,
                    shadow=shadow, caption_white=white)
    (output / "samples.json").write_text(json.dumps(evidence, indent=2))

    # Effects.tsx only defines these fills via the parent/first-child and
    # adjacent-sibling/last-child selectors. Verify both stop order and shape.
    check(near(radial[0], (255,255,255)) and near(radial[1], (168,193,247), 10)
          and all(near(c, radial[1]) for c in radial[2:5]) and near(radial[5], (88,136,240), 10),
          "Missing radial gradient or first-child selector")
    check(all(near(c, expected, 8) for c, expected in zip(conic,
              [(239,68,68), (137,133,81), (34,197,94), (47,164,170), (59,130,246)])),
          "Missing conic gradient or adjacent last-child selector")
    check(white > 180, "Missing white caption selected under #control")
    check(all(a[0] < b[0] for a,b in zip(shadow, shadow[1:])) and shadow[0][0] < 224
          and shadow[-1] == (241,245,249), "Missing soft shadow outside button")

    # Reject blinking, movement of the entire scene or a frozen placeholder.
    spin = [s["spin"] for s in motion]
    check(all(1450 <= s["area"] <= 1650 and s["green"] == 92 for s in spin)
          and len({s["width"] for s in spin}) >= 3
          and max(s["width"] for s in spin) - min(s["width"] for s in spin) >= 6,
          "Spin did not rotate a constant-area tile")
    ping = [s["ping"] for s in motion]
    check(any(not s["area"] for s in ping) and
          any(0 < a["width"] < 56 and b["width"] >= 64 and a["green"] < b["green"]
              for i, a in enumerate(ping) for b in ping[i+1:i+6]),
          "Ping did not expand and fade")
    pulse = [s["pulse"] for s in motion]
    check(all(s["width"] == 40 and s["top"] == 344 for s in pulse)
          and max(s["green"] for s in pulse) - min(s["green"] for s in pulse) >= 60,
          "Pulse opacity did not vary in place")
    bounce = [s["bounce"] for s in motion]
    check(all(s["width"] == 40 and s["green"] == 92 for s in bounce)
          and max(s["top"] for s in bounce) - min(s["top"] for s in bounce) >= 7,
          "Bounce did not travel vertically")

    blue, green = (37,99,235), (34,197,94)
    colors = [s["rgb"] for s in button]
    check(all(color(p,75,507) == blue for _, p in initial) and colors[-1] == green,
          "Click did not switch blue to green")
    check(len({c for c in colors if 110 <= c[1] <= 185}) >= 3 and
          all(a[1] <= b[1] and a[2] >= b[2] for a,b in zip(colors, colors[1:])) and
          any(near(c,(36,148,165),24) for c in colors),
          "Missing intermediate transition colors")



def run(args, work):
    args.output.mkdir(exist_ok=True, parents=True)
    log = args.output / "effects.log"
    log.write_text("")
    cmd = machine(image(work, inject, entry=ENTRY), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            if "QMP" not in json.loads(proc.stdout.readline()):
                raise RuntimeError("No QMP greeting")
            qmp(proc, "qmp_capabilities")
            wait_for(proc, log, "nsh: loaded "+ENTRY, time.monotonic()+args.timeout)
            exercise(proc, args, work)
            log_text = log.read_text(errors="replace")
            if any(error in log_text for error in ("login:", "abort!!", "nsh: Error", "QuickJS exception", "NSH_UNAVAILABLE")):
                raise RuntimeError(f"Guest error, see {log}")
            print("PASS spin, ping, pulse, bounce, scoped gradients, caption, shadow and button transition")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as d:
        run(parser.parse_args(), Path(d))
