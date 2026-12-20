"""Verify live file changes and document hits with a real guest shell."""
import argparse
from pathlib import Path
import shutil
import tempfile
import time
from test_desktop import PORT, W, controls, pixel, qmp, run, start_desktop, click


def exercise(proc, work, terminal, timeout):
    checkpoint, _ = start_desktop(proc, work, terminal, timeout)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": n} for n in names])
        time.sleep(.16)

    def selected(d):
        return pixel(d, 1250, 343) == b"\x35\x6d\xdb"

    def text(d, a, b):
        return b"".join(d[(y*W+a)*3:(y*W+b)*3] for y in range(345, 397))

    def search(word):
        key("ctrl", "spc")
        checkpoint("open-"+word, selected)
        for k in word:
            key(k)

    click(proc, terminal)
    checkpoint("terminal", controls)
    search("fluxkey")
    checkpoint("absent", lambda d: not selected(d))
    key("esc")
    checkpoint("dismissed", controls)
    for k in [*"shell", "spc", "slash", *"data", "slash", *"live", "ret"]:
        key(k)
    time.sleep(3)
    search("fluxkey")
    initial = checkpoint("created", selected)
    modified = checkpoint("modified", lambda d: selected(d) and
                          text(d, 1410, 1800) != text(initial, 1410, 1800))
    checkpoint("moved", lambda d: selected(d) and
               text(d, 800, 1280) != text(modified, 800, 1280))
    checkpoint("removed", lambda d: not selected(d))
    key("esc")
    checkpoint("return", controls)
    search("endmarker")
    checkpoint("end-of-file", selected)
    key("ret")
    def reader(d):
        point = controls(d)
        if not point or selected(d):
            return False
        x, y = point
        # Confirm actual repeated lines and a blank region on their right.
        return (sum(max(pixel(d, x+i, y+j)) < 55 for i in range(50)
                    for j in range(80, 180)) > 200 and
                min(pixel(d, x+150, y+99)) > 175)

    checkpoint("reader", reader)
    print("SPOTLIGHT_OK")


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
        folder = data / "watch"
        folder.mkdir()
        folder.chmod(0o777)
        (data / "document.md").write_text("line of text\n" * 61000 + "ENDMARKER\n")
        private = data / "unreadable.txt"
        private.write_text("FluxKey not accessible")
        private.chmod(0o400)  # mke2fs needs host read access. Guest misa is not the owner.
        for word in ("first", "other"):
            (data / word).write_text("FluxKey "+word)
        (data / "live").write_text("""cp /data/first /data/watch/alpha.txt
sleep 9
cp /data/other /data/watch/alpha.txt
sleep 8
cp /data/watch/alpha.txt /data/watch/bravo.txt
rm /data/watch/alpha.txt
sleep 6
rm /data/watch/bravo.txt
""")
        run(args, Path(tmp), exercise)
