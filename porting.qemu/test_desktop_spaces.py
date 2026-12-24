"""Exercise the four Misa workspaces, search shortcuts, focus and window state.

Uses the default 2560x1440 desktop. Pass --hvf on Apple Silicon.
"""
import time

from test_desktop import W, click, controls, main, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, desk = start_desktop(proc, work, terminal, timeout)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(0.22)

    def active(d, n):
        # Sample the white ring of the selected desktop, away from its digit.
        return [i for i in range(1, 5) if min(pixel(d, 1192 + 35*i, 10)) > 220] == [n]

    def wait(name, space, predicate):
        return checkpoint(name, lambda d: active(d, space) and predicate(d))

    def selected(d):
        return d.count(b"\x35\x6d\xdb") > 40000

    def center(d):
        return [pixel(d, x, y) for y in range(400, 950, 50) for x in range(800, 1750, 90)]

    x, y = terminal

    def empty(d):
        return not controls(d) and center(d) == center(desk)

    key("ctrl", "spc")
    wait("global-search", 1, selected)
    for letter in "term":
        key(letter)
    key("ret")
    term = wait("search-launched-terminal", 1,
                lambda d: controls(d) and max(pixel(d, 1200, 600)) < 110)
    key("ctrl", "2")
    wait("second-empty", 2, empty)
    click(proc, (x-200, y))
    files = wait("files", 2, lambda d: controls(d) and min(pixel(d, 1200, 900)) > 220)
    key("ctrl", "alt", "3")
    moved = wait("moved", 3, lambda d: controls(d) == controls(files) and center(d) == center(files))
    key("ctrl", "2")
    wait("source-empty", 2, empty)
    click(proc, (1227, 20))
    wait("terminal-refocused", 1, lambda d: controls(d) == controls(term))
    for k in ("l", "s", "spc", "slash", "a", "p", "p", "s", "ret"):
        key(k)
    # Directory output is bright blue. Count only inside the terminal body.
    def output(d):
        return sum(d[(i*W + 720)*3:(i*W + 1830)*3].count(b"\x8f\xc5\xff")
                   for i in range(420, 660)) > 45

    wait("command-output", 1, output)
    key("ctrl", "3")
    wait("returned-files", 3, lambda d: controls(d) == controls(moved))
    click(proc, controls(moved))
    wait("minimized", 3, empty)
    key("ctrl", "4")
    wait("fourth-empty", 4, empty)
    click(proc, (2201, 20))
    wait("menubar-search", 4, selected)
    key("esc")
    wait("escaped", 4, empty)
    key("ctrl", "3")
    wait("still-minimized", 3, empty)
    click(proc, (x-200, y))
    wait("restored", 3, lambda d: controls(d) == controls(files) and center(d) == center(files))
    key("ctrl", "1")
    wait("terminal-preserved", 1, lambda d: controls(d) == controls(term) and output(d))
    print("SPACES_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
