"""Exercise live off-space previews, thumbnail drops, focus and title-bar transfer."""
import time
from test_desktop import H, W, button, click, controls, main, move, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)

    def key(*keys):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": n} for n in keys])
        time.sleep(0.2)

    def active(d, n):
        return min(pixel(d, 1192+35*n, 10)) > 220

    def terminal_at(d, desk):
        # The dark terminal is centered on a bright mountain backdrop.
        return max(pixel(d, 467+542*(desk-1), 162)) < 65

    def live_graph(d):
        # Isolate the plot, excluding the pointer, counters and top strip.
        return b"".join(d[3*(y*W+1350):3*(y*W+2420)] for y in range(680, 920, 3))

    def text(d):
        return b"".join(d[3*(y*W+730):3*(y*W+1800)] for y in range(430, 650))

    click(proc, terminal)
    initial = checkpoint("terminal", controls)
    key("ctrl", "2")
    checkpoint("blank", lambda d: active(d, 2) and not controls(d))
    # Activity is the first tile after the separator (also without NSH).
    click(proc, (W//2+(W//2-terminal[0])+100, terminal[1]))
    def activity(d):
        # xcores can open anywhere, including below row 900. Verify the
        # grid, plot surface and violet labels below its traffic lights.
        point = controls(d)
        if not point or not active(d, 2):
            return False
        x, y = point
        body = b"".join(d[3*(j*W+x):3*(j*W+min(W, x+360))]
                        for j in range(y+28, min(H, y+224)))
        return (body.count(b"\x88\x88\x88") > 1500 and
                body.count(b"\xbb\xbb\xbb") > 500 and
                body.count(b"\x88\x88\xcc") > 500)

    checkpoint("activity", activity)
    key("ctrl", "1")
    checkpoint("return", lambda d: active(d, 1) and controls(d) == controls(initial))
    key("ctrl", "0")

    def source(d):
        return not controls(d) and terminal_at(d, 1) and not terminal_at(d, 3)

    first = checkpoint("overview", source)
    plot = live_graph(first)
    checkpoint("off-space-update", lambda d: source(d) and live_graph(d) != plot)

    def drag_card():
        move(proc, 680, 870)
        button(proc, True)
        move(proc, 1551, 120)
        checkpoint("drag", lambda d: max(pixel(d, 1510, 140)) < 65)

    drag_card()
    key("esc")
    button(proc, False)
    checkpoint("cancel", lambda d: controls(d) == controls(initial) and active(d, 1))
    click(proc, (2156, 20))
    checkpoint("icon-opened", source)
    drag_card()
    button(proc, False)
    move(proc, 2100, 910)
    checkpoint("drop", lambda d: not terminal_at(d, 1) and terminal_at(d, 3))
    click(proc, (680, 870))
    checkpoint("focus", lambda d: active(d, 3) and controls(d) == controls(initial))
    for c in ("l", "s", "spc", "slash", "a", "p", "p", "s", "ret"):
        key(c)
    output = checkpoint("command", lambda d: text(d).count(b"\x8f\xc5\xff") > 45)
    point = controls(output)
    move(proc, point[0]+300, point[1])
    button(proc, True)
    move(proc, 980, 300)
    move(proc, 1227, 20)
    checkpoint("target", lambda d: controls(d) == point and
               pixel(d, 1212, 15) != pixel(output, 1212, 15))
    button(proc, False)
    move(proc, 2100, 910)
    checkpoint("transfer", lambda d: active(d, 1) and controls(d) == point and
               text(d).count(b"\x8f\xc5\xff") > 45)
    key("ctrl", "3")
    checkpoint("vacated", lambda d: active(d, 3) and not controls(d))
    print("OVERVIEW_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
