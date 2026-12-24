"""Exercise Alt+Space through the physical keyboard, shell and application grid."""
import time
from test_desktop import W, click, controls, main, pixel, qmp, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)

    def key(*names):
        qmp(proc, 'send-key', keys=[dict(type='qcode', data=n) for n in names])
        time.sleep(.17)

    def typein(s):
        for c in s:
            key(c)

    def composing(d):
        return pixel(d, 1030, 98) == b'\x71\xb7\xff'

    def strip(d):
        return b''.join(d[(y*W+980)*3:(y*W+1640)*3] for y in range(53, 96))

    def ink(d, x, y, w, h):
        return [(i, j) for j in range(h) for i in range(w)
                if min(pixel(d, x+i, y+j)) > 190]

    click(proc, terminal)
    point = controls(checkpoint('terminal', controls))
    typein("echo")
    key("spc")
    key("alt", "spc")
    typein("zhong")
    # On TCG the underline can appear when only "zho" has reached xim.
    # Require the final n/g and the first candidate before saving page one.
    def zhong(d):
        return (composing(d) and len(ink(d, 1057, 53, 11, 43)) > 12 and
                len(ink(d, 1071, 53, 12, 43)) > 12 and
                len(ink(d, 1119, 53, 20, 43)) > 50)

    first = checkpoint("pinyin", zhong)
    key('equal')
    checkpoint('paged', lambda d: composing(d) and strip(d) != strip(first))
    key('minus')
    checkpoint('back', lambda d: strip(d) == strip(first))
    key('1')
    typein("wen")
    key("spc")
    # Compare both input glyphs with the echoed output after deleting 文.
    def line(d):
        return ink(d, 715, 415, 900, 30)

    two = checkpoint("two", lambda d: not composing(d) and controls(d) == point)
    key('backspace')
    checkpoint("deleted", lambda d: len(line(two)) > len(line(d))+30)
    key('ret')

    def echoed(d):
        # The leading 中 of the next line is followed by a shell prompt.
        left = set(ink(d, 718, 454, 20, 24))
        if len(left)<100 or len(ink(d, 750, 450, 425, 30))<300:
            return False
        # Find the same glyph on the command line. The prompt length
        # depends on PID and cwd, so avoid a fixed input column.
        return any(len(left ^ set(ink(d, x, 419, 20, 24)))<45
                   for x in range(1130, 1760))

    checkpoint("echoed", echoed)
    typein("ni")
    checkpoint("pending", composing)
    click(proc, (terminal[0]-100, terminal[1]))
    checkpoint("focus-cancel", lambda d: controls(d) and controls(d)!=point and not composing(d))
    # Not a built-in phrase. Select each remaining syllable in sequence.
    typein("zhongwenjian")
    checkpoint("split", composing)
    key("spc")
    checkpoint("suffix", composing)
    key("esc")
    key("backspace")
    typein("zhongduan")
    key("spc")

    def filtered(d):
        return not composing(d) and max(pixel(d, 855, 524)) < 100 and min(pixel(d, 1060, 524)) > 200

    checkpoint("terminal-only", filtered)
    key("ret")
    checkpoint("activated", lambda d: controls(d)==point and echoed(d))
    key("alt", "spc")
    for k in ("l", "s", "spc", "slash", "a", "p", "p", "s", "ret"):
        key(k)
    checkpoint("english", lambda d: d[W*470*3:W*810*3].count(b'\x8f\xc5\xff') > 45)
    print("IME_OK")


if __name__ == "__main__":
    main(exercise, __doc__)
