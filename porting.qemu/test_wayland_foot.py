"""Exercise the default Foot port and the original terminal on private guest disks."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat, arguments

# The original grid doesn't recognize colon-separated colors or REP. Check both
# against the guest framebuffer, independent of which launcher log was printed.
COLOR = bytes.fromhex("285a97")
SAMPLE = (b"\033[2J\033[H\033[48:2::40:90:151mX\033[4b\033[0m\r\n"
          b"\033[1;36mFoot on EwokOS\033[0m   True color and character repeat\r\n")


def install_probe(root):
    sdk = PORT.parent / "system/build_aarch64/virt"
    probe = PORT.parent / "system/xwin/apps/foot/tests/keys.c"
    obj = root.parent / "keys.o"
    subprocess.run(["aarch64-none-elf-gcc", "-march=armv8-a", "-mno-outline-atomics",
                    "-O2", "-std=c99", "-D__ewokos__=1", "-Wall", "-Wextra", "-Werror",
                    "-I", sdk/"include", "-c", probe, "-o", obj], check=True)
    subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-o", root/"bin/fk",
                    "-L", sdk/"lib", "-lsocket", "--start-group", "-lewoksys", "-lc",
                    "-lgloss", "-lopenlibm", "--end-group"], check=True)


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    fallback = work.name == "fallback"
    start = seat.key("alt", "ret")
    if not fallback:
        seat.wait("FOOT_START backend=ewokos", start)
    seat.wait("P11_READY key=terminal ", start)
    seat.wait("P18_PTY rows=21 cols=126 verified=1 slot=0", start)
    time.sleep(.7)
    for key in ("c", "a", "t", "spc", "slash", "e", "t", "c", "slash", "f", "t", "ret"):
        seat.key(key)
    time.sleep(.7)
    seat.shot("terminal")
    image = work / "screen.ppm"
    qmp(proc, "screendump", filename=str(image), format="ppm")
    pixels = image.read_bytes().split(b"\n", 3)[3]
    if len(pixels) != W * H * 3:
        raise RuntimeError("Unexpected framebuffer dimensions")
    # P26 reference dimensions are 20x44 physical pixels per character.
    row = pixels[3*(292*W+20):3*(292*W+140)]
    match = row[:300] == COLOR * 100 and row[300:303] != COLOR
    if match == fallback or ("FOOT_START " in seat.log()[start:]) == fallback:
        raise RuntimeError("Unexpected terminal backend or REP output")
    if not fallback:
        if row[300:303] != bytes.fromhex("182532"):
            raise RuntimeError("foot.ini background did not reach the framebuffer")
        seat.key("f")
        seat.key("k")
        seat.wait("FOOT_KEYS ready", seat.key("ret"))
        seat.key("f5")
        seat.wait("FOOT_KEYS PASS", seat.key("ctrl", "up"))
        time.sleep(.5)
    for key in "exit":
        seat.key(key)
    seat.wait("P26_PTY closed slot=0", seat.key("ret"))
    print("PASS", work.name, "terminal, PTY and exit")


if __name__ == "__main__":
    args = arguments()
    source, dest = args.root, args.output
    with tempfile.TemporaryDirectory() as tmp:
        args.root = shutil.copytree(source, Path(tmp) / "root")
        install_probe(args.root)
        config = args.root / "home/misa/.config/foot/foot.ini"
        config.parent.mkdir(parents=True, exist_ok=True)
        config.write_text("[main]\nfont=monospace:size=16\n[colors]\nbackground=182532\n")
        (args.root / "etc/ft").write_bytes(SAMPLE)
        for variant in ("foot", "fallback"):
            work = Path(tmp) / variant
            work.mkdir()
            args.output = dest / variant
            if variant == "fallback":
                (args.root / "bin/foot").rename(args.root / "bin/foot.disabled")
            boot(args, work, exercise)
