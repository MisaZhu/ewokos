"""Check the direction and continuity of real space transitions in QEMU."""
import time

from test_desktop import W, click, controls, main, move, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, desktop = start_desktop(proc, work, terminal, timeout)
    move(proc, 2100, 910)
    desktop = checkpoint("stationary", lambda d: True)
    click(proc, terminal)
    opened = checkpoint("terminal", controls)
    x, y = controls(opened)
    # The center row of the red close button is a stable marker for a
    # horizontal translation. Compare the menu and Dock separately.
    row = (y * W) * 3

    def marker(d):
        offset = d.find(b"\xff\x5c\x59" * 6, row, row + W*3)
        return None if offset < 0 else (offset-row)//3

    def switch(space):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": k}
                                    for k in ("ctrl", str(space))], **{"hold-time": 40})

    def observe(space, outgoing):
        switch(space)
        path = work / "slide.ppm"
        end = time.monotonic() + 1
        positions = []
        while time.monotonic() < end:
            qmp(proc, "screendump", filename=str(path), format="ppm")
            data = path.read_bytes().split(b"\n", 3)[3]
            pos = marker(data)
            if pos is None or (positions and pos == positions[-1]):
                continue
            positions.append(pos)
            for px, py in [(64, 20), (terminal[0]-12, terminal[1])]:
                if pixel(data, px, py) != pixel(opened, px, py):
                    raise RuntimeError("Menu or Dock moved with the workspace")
        print("slide to", space, positions, flush=True)
        if not outgoing:
            positions.reverse()
        if (len(set(positions)) < 3 or max(positions)-min(positions) < 160
                or any(a < b for a, b in zip(positions, positions[1:]))):
            raise RuntimeError("Missing intermediate positions or reversed slide")

    def stable(d, reference):
        # Compare entire scan lines, skipping only the live clock tile
        # and the blinking cursor on the first terminal line.
        different = 0
        for j in range(40, 1290):
            start = 305 if j < 340 else 0
            if 390 <= j < 454:
                start = 1400
            a, b = (j*W+start)*3, (j+1)*W*3
            if d[a:b] != reference[a:b]:
                # Allow isolated subpixel rounding in translucent corners.
                different += sum(a != b for a, b in zip(d[a:b], reference[a:b]))
                if different > 192:
                    return False
        return True

    observe(2, True)
    checkpoint("empty", lambda d: not controls(d) and stable(d, desktop))
    observe(1, False)
    checkpoint("returned", lambda d: controls(d) == (x, y) and stable(d, opened))
    # Reverse before the first transition can finish. No stale overlay
    # may remain and the same terminal must still receive keyboard events.
    switch(4)
    time.sleep(.15)
    switch(1)
    time.sleep(.65)
    checkpoint("interrupted", lambda d: controls(d) == (x, y) and stable(d, opened))
    for k in ("l", "s", "spc", "slash", "a", "p", "p", "s", "ret"):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": k}])
        time.sleep(.2)
    checkpoint("focused", lambda d: controls(d) == (x, y) and
               sum(d[(i*W+720)*3:(i*W+1830)*3].count(b"\x8f\xc5\xff")
                   for i in range(420, 660)) > 45)
    print("SLIDE_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
