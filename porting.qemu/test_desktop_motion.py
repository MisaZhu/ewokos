"""Verify Dock and window motion on the default 2560x1440 Misa desktop.

Use QMP PPM bursts rather than PNGs so the test observes intermediate
geometry, not just the before and after states. Prefer --hvf on Apple Silicon.
"""

import argparse
import json
from pathlib import Path
import tempfile
import time

from test_desktop import PORT, W, H, button, click, controls, move, pixel, qmp, run


def exercise(proc, work, terminal, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    path = work / "motion.ppm"
    x, y = terminal

    def frame():
        qmp(proc, "screendump", filename=str(path), format="ppm")
        with path.open("rb") as f:
            if (f.readline().strip(), f.readline().split(), f.readline().strip()) != (
                    b"P6", [b"2560", b"1440"], b"255"):
                return None
            return f.read()

    def save(name):
        qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")

    def check(ok, message):
        if not ok:
            save("failure")
            raise RuntimeError(message)

    def hover(px, py):
        qmp(proc, "input-send-event", events=[
            {"type": "abs", "data": {"axis": axis, "value": round(p * 32767 / size)}}
            for axis, p, size in (("x", px, W), ("y", py, H))])

    def burst(name, measure):
        end = time.monotonic() + 0.92
        values = []
        while time.monotonic() < end:
            result = measure(frame())
            if not values or result != values[-1]:
                values.append(result)
        print(name, values, flush=True)
        return values

    def edge(data):
        # Avoid the cursor and the white command prompt over the terminal tile.
        return next((j for j in range(y-68, y) if max(pixel(data, x-12, j)) < 65), y)

    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        time.sleep(.25)
        data = frame()
        if data and y-49 < edge(data) < y-30 and any(
                min(pixel(data, x+i, y+j)) > 200
                for i in range(-28, 28) for j in range(-25, 20)):
            break
    else:
        raise RuntimeError("Dock missing")
    base = edge(data)
    hover(x, y)
    up = burst("hover", edge)
    peak = up[-1]
    check(base-peak >= 9 and len({v for v in up if peak < v < base}) >= 2,
          "Dock did not animate in")
    time.sleep(1.2)
    check(edge(frame()) == peak, "stationary hover expired")
    save("hover")
    hover(2100, 910)
    down = burst("leave", edge)
    check(down[-1] == base and len({v for v in down if peak < v < base}) >= 2,
          "Dock did not animate back after a pointer jump")
    click(proc, terminal)
    origin = controls(frame())
    check(origin, "Terminal did not open")

    def red(data):
        # The red close button scales with the snapshot. Follow its vertical
        # position; a static frame or an instantaneous state change cannot pass.
        i = data.find(b"\xff\x5c\x59"*3, W*40*3)
        return i//(W*3) if i >= 0 else None

    def transition(name, point, start, end):
        move(proc, *point)
        button(proc, True)
        qmp(proc, "input-send-event", events=[
            {"type": "btn", "data": {"button": "left", "down": False}}])
        positions = burst(name, red)
        lo, hi = sorted((start, end))
        seen = [v for v in positions if v is not None and lo+15 < v < hi-15]
        check(len(set(seen)) >= 3 and (seen[-1]-seen[0])*(end-start) > 0,
              name + " missing intermediate motion in the expected direction")
        move(proc, 2100, 910)
        save(name)
        return controls(frame())

    mx = transition("maximize", (origin[0]+28, origin[1]), origin[1], 60)
    check(mx and mx[0] < 80 and mx[1] < 90, "not maximized")
    normal = transition("normal", (mx[0]+28, mx[1]), mx[1], origin[1])
    check(normal == origin, "normal geometry changed")
    check(transition("minimize", normal, normal[1], y) is None, "not minimized")
    check(transition("restore", terminal, y, origin[1]) == origin, "not restored")
    print("MOTION_OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp), exercise)
