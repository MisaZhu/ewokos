"""Compose Chinese syllables and open a spaced UTF-8 filename beyond 384 entries."""
import argparse
from pathlib import Path
import shutil
import tempfile
import time

from test_desktop import PORT, controls, pixel, qmp, run, start_desktop


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(0.17)

    def selected(data):
        return pixel(data, 1250, 343) == b"\x35\x6d\xdb"

    def glyphs(data):
        return [pixel(data, x, y) for y in range(240, 304) for x in range(800, 881)]

    def candidates(data):
        return [pixel(data, x, y) for y in range(910, 975) for x in range(806, 1100)]

    key("ctrl", "spc")
    checkpoint("opened", selected)
    key("tab")
    for c in "zhong":
        key(c)
    first = checkpoint("pinyin", selected)
    key("equal")
    checkpoint("next-page", lambda d: candidates(d) != candidates(first))
    key("minus")
    checkpoint("first-page", lambda d: candidates(d) == candidates(first))
    key("1")
    prefix = checkpoint("committed", lambda d: selected(d) and glyphs(d) != glyphs(first))
    for c in "wen":
        key(c)
    key("spc")
    both = checkpoint("two-hanzi", lambda d: selected(d) and glyphs(d) != glyphs(prefix))
    key("backspace")
    checkpoint("utf8-backspace", lambda d: selected(d) and glyphs(d) == glyphs(prefix))
    key("backspace")
    for c in "zhongwen":
        key(c)
    key("spc")
    checkpoint("retyped", lambda d: selected(d) and glyphs(d) == glyphs(both))
    key("ret")

    def loaded(d):
        point = controls(d)
        if not point or selected(d):
            return False
        x, y = point
        # Verify the monitor and cable in the decoded apple_ad.png fixture.
        yellow = red = 0
        for dy in range(90, 295):
            for dx in range(-35, 155):
                r, g, b = pixel(d, x+dx, y+dy)
                if dy < 165 and r > 155 and g > 135 and b < 100:
                    yellow += 1
                if dy > 165 and r > 155 and g < 90 and b < 90:
                    red += 1
        return yellow > 40 and red > 40

    checkpoint("loaded", loaded)
    key("ctrl", "spc")
    checkpoint("app-search", selected)
    key("tab")
    for c in "zhongduan":
        key(c)
    key("spc")
    checkpoint("terminal-alias", selected)
    key("ret")
    checkpoint("terminal", lambda d: controls(d) and max(pixel(d, 1200, 600)) < 110
               and controls(d)[0] > 500)
    print("CHINESE_OK")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        args.root = Path(shutil.copytree(args.root, Path(tmp) / "root", symlinks=True))
        data = args.root / "data"
        for i in range(400):
            (data / f"padding-{i}.txt").touch()
        folder = data / "测试 文件夹"
        folder.mkdir()
        shutil.copyfile(data / "test/apple_ad.png", folder / "中文 图.png")
        run(args, Path(tmp), exercise)
