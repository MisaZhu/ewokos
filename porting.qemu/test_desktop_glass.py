"""Verify Control Center backdrop blur against a moving Files edge.

Use the same AArch64 guest and CLI arguments as test_desktop.py.
"""

from test_desktop import button, click, controls, main, move, pixel, start_desktop


def strip(frame, x):
    # This row crosses empty panel background, clear of glyphs and controls.
    return [sum(pixel(frame, i, 205)) // 3 for i in range(x-20, x+21)]


def sharp_edge(frame):
    return max(range(2230, 2450), key=lambda x: strip(frame, x)[19] - strip(frame, x)[20])


def inspect(proc, checkpoint, target):
    clear = checkpoint(f"clear-{target}", lambda d: controls(d) and
                       strip(d, target)[0] - strip(d, target)[-1] > 110)
    x = sharp_edge(clear)
    raw = strip(clear, x)
    if abs(x-target) > 12 or raw[19]-raw[20] < 60:
        raise RuntimeError(f"No sharp Files edge at {target}: {x}, {raw}")
    click(proc, (2345, 20))
    glass = checkpoint(f"glass-{target}", lambda d: strip(d, x)[0] < 130)
    profile = strip(glass, x)
    contrast = profile[0]-profile[-1]
    steps = [a-b for a, b in zip(profile, profile[1:])]
    print("edge", x, "raw", raw, "glass", profile, flush=True)
    # Flat opaque fill has no contrast. A translucent tint alone preserves
    # the steep edge. Real blur spreads the change over several pixels.
    if (contrast < 15 or max(steps) > contrast * 0.42 or
            sum(profile[-1]+3 < a < profile[0]-3 for a in profile) < 5):
        raise RuntimeError(f"Expected a blurred transition at {x}")
    click(proc, (2345, 20))
    checkpoint(f"restored-{target}", lambda d: strip(d, x) == raw)
    return x, glass


def run_glass(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)
    click(proc, (terminal[0]-200, terminal[1]))
    checkpoint("files", controls)
    move(proc, 1200, 290)
    button(proc, True)
    move(proc, 1400, 225)
    move(proc, 1600, 145)
    button(proc, False)
    old, before = inspect(proc, checkpoint, 2303)
    move(proc, 1600, 145)
    button(proc, True)
    move(proc, 1650, 145)
    move(proc, 1700, 145)
    button(proc, False)
    new, after = inspect(proc, checkpoint, 2403)
    if new-old < 80 or strip(after, old)[-1] - strip(before, old)[-1] < 15:
        raise RuntimeError("Blur did not track the new position")
    print("GLASS_OK")


if __name__ == "__main__":
    main(run_glass, __doc__)
