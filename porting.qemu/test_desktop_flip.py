"""Measure scanline coherence across ten real desktop transitions in QEMU."""

import time
from test_desktop import W, click, controls, main, move, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)
    click(proc, (terminal[0] - 200, terminal[1]))
    opened = checkpoint("files", controls)
    # Files has a straight, solid white right edge. A partially copied
    # framebuffer presents this edge at two different x positions.
    marker = pixel(opened, 1700, 900) * 8
    path = work / "scan.ppm"

    def edge(frame):
        result = set()
        for y in range(662, 1110, 7):
            row = y * W * 3
            pos = frame.rfind(marker, row, row + W * 3)
            result.add((pos - row) // 3 if pos >= 0 else -1)
        return result

    initial = edge(opened)
    if len(initial) != 1 or min(initial) < 1800:
        raise RuntimeError(f"Unexpected Files geometry {initial}")
    torn = frames = 0
    for number in range(10):
        target = "1" if number % 2 else "2"
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": k}
                                    for k in ("ctrl", target)], **{"hold-time": 40})
        until = time.monotonic() + 0.76
        positions = []
        while time.monotonic() < until:
            qmp(proc, "screendump", filename=str(path), format="ppm")
            frame = path.read_bytes().split(b"\n", 3)[3]
            seen = edge(frame)
            frames += 1
            if len(seen) != 1:
                torn += 1
            if not positions or positions[-1] != seen:
                positions.append(seen)
        print(target, positions, flush=True)
        if len(positions) < 4 or positions[-1] != (initial if target == "1" else {-1}):
            raise RuntimeError("Slide skipped or did not settle")
    print("Frames", frames, "torn", torn, flush=True)
    if torn:
        raise RuntimeError("Split edges in scanout")
    # Force two small cursor updates and check that no stale cursor returns.
    move(proc, 1620, 850)
    checkpoint("pointer", lambda d: pixel(d, 1622, 854) != pixel(opened, 1622, 854))
    move(proc, 2100, 910)
    checkpoint("restored", lambda d: all(
        d[(j*W+1610)*3:(j*W+1660)*3] == opened[(j*W+1610)*3:(j*W+1660)*3]
        for j in range(830, 900)))
    print("FLIP_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
