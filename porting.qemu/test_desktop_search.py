"""Exercise the desktop search filter, navigation, viewers and cancellation."""
import time

from test_desktop import click, controls, main, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(0.2)

    def type_text(text):
        for c in text:
            key(c)

    def selected(data, index):
        return pixel(data, 910, 368 + index*96) == b"\x35\x6d\xdb"

    def search(name):
        key("ctrl", "spc")
        return checkpoint(name, lambda data: selected(data, 0))

    search("initial")
    type_text("applezz")
    checkpoint("no-results", lambda data: not selected(data, 0))
    key("backspace")
    key("backspace")
    checkpoint("two-images", lambda data: selected(data, 0))
    key("down")
    checkpoint("second-image", lambda data: selected(data, 1))
    key("ret")
    def advertisement(data):
        point = controls(data)
        if not point or selected(data, 1):
            return False
        # apple_ad.png is a 216 x 240 line drawing. Its yellow monitor
        # sits above the red cable, both inside the active viewer body.
        x, y = point
        yellow = red = 0
        for dy in range(90, 295):
            for dx in range(-35, 155):
                r, g, b = pixel(data, x+dx, y+dy)
                if dy < 165 and r > 155 and g > 135 and b < 100:
                    yellow += 1
                if dy > 165 and r > 155 and g < 90 and b < 90:
                    red += 1
        return yellow > 40 and red > 40

    checkpoint("image-loaded", advertisement)
    search("second-search")
    type_text("settings")
    checkpoint("settings", lambda data: selected(data, 0))
    # Fonts is the second setting in the default image. Its violet list
    # and gray font preview distinguish it from the previous viewer.
    click(proc, (920, 464))

    def font_window(data):
        point = controls(data)
        if not point or selected(data, 0):
            return False
        x, y = point
        return (pixel(data, x+100, y+500) == bytes((136, 136, 204)) and
                min(pixel(data, x+500, y+500)) > 200)

    settings = checkpoint("fonts-opened", font_window)
    x, y = controls(settings)
    click(proc, (x+45, y+78))

    def preview(data):
        return [pixel(data, x+dx, y+dy)
                for dx in range(220, 500, 3) for dy in range(40, 300, 3)]

    original = preview(settings)
    changed = checkpoint("font-selected", lambda d: font_window(d) and preview(d) != original)
    search("third-search")
    key("esc")
    checkpoint("escaped", lambda d: controls(d) == (x, y) and
               not selected(d, 0) and preview(d) == preview(changed))
    print("SEARCH_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
