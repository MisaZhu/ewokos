"""Exercise tmux from Foot using real keystrokes and a disposable guest disk."""
from pathlib import Path
import shutil
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments

STATUS = bytes.fromhex("00cd00")
LEFT = bytes.fromhex("285a97")
RIGHT = bytes.fromhex("ac4673")


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)

    def command(text):
        for ch in text:
            seat.key({" ": "spc", "/": "slash", "-": "minus"}.get(ch, ch))
        return seat.key("ret")

    def prefix(*keys):
        seat.key("ctrl", "b")
        return seat.key(*keys)

    def screen(name, *expected):
        # Each marker spans multiple character cells. A single antialiased
        # glyph or a matching pixel in the wallpaper cannot pass this check.
        path = work / "screen.ppm"
        deadline = time.monotonic() + timeout
        while True:
            time.sleep(.25)
            seat.log()
            qmp(proc, "screendump", filename=str(path), format="ppm")
            pixels = path.read_bytes().split(b"\n", 3)[3]
            if len(pixels) != W * H * 3:
                raise RuntimeError("Unexpected framebuffer dimensions")
            visible = {color for color in (STATUS, LEFT, RIGHT) if color * 60 in pixels}
            if visible == set(expected):
                seat.shot(name)
                return
            if time.monotonic() > deadline:
                raise RuntimeError(f"{name} unexpected marker set {visible}")

    def launch():
        start = seat.key("alt", "ret")
        seat.wait("FOOT_START backend=ewokos", start)
        seat.wait("P18_PTY rows=21 cols=126 verified=1 slot=0", start)
        time.sleep(.7)

    launch()
    start = command("tmux")
    seat.wait("TMUX_READY", start)
    seat.wait("TMUX_ATTACH", start)
    screen("initial", STATUS)
    command("cat /etc/mp")
    screen("first", STATUS, LEFT)
    seat.wait("TMUX_PANE open slot=1", prefix("shift", "5"))
    time.sleep(.5)
    command("cat /etc/mq")
    screen("split", STATUS, LEFT, RIGHT)
    prefix("z")
    screen("zoom", STATUS, RIGHT)
    prefix("z")
    seat.wait("TMUX_PANE open slot=2", prefix("shift", "apostrophe"))
    screen("stack", STATUS, LEFT, RIGHT)
    seat.wait("TMUX_PANE open slot=3", prefix("c"))
    screen("window", STATUS)
    prefix("p")
    screen("previous", STATUS, LEFT, RIGHT)
    seat.wait("TMUX_DETACH", prefix("d"))
    screen("detached")
    command("tmux ls")
    seat.shot("list")
    seat.wait("TMUX_ATTACH", command("tmux a"))
    screen("attached", STATUS, LEFT, RIGHT)
    seat.wait("P26_PTY closed slot=0", seat.key("ctrl", "shift", "w"))
    time.sleep(1)
    launch()
    seat.wait("TMUX_ATTACH", command("tmux attach"))
    screen("reopened", STATUS, LEFT, RIGHT)
    seat.wait("TMUX_DETACH", prefix("d"))
    start = command("tmux kill-server")
    seat.wait("TMUX_STOP", start)
    for slot in range(4):
        seat.wait(f"TMUX_PANE close slot={slot}", start)
    seat.wait("TMUX_READY", command("tmux new -d -s dev"))
    seat.wait("TMUX_ATTACH", command("tmux a -t dev"))
    screen("named", STATUS)
    seat.wait("P18_PTY rows=21 cols=126 verified=1 slot=1", seat.key("ctrl", "shift", "t"))
    time.sleep(.6)
    seat.wait("TMUX_ATTACH", command("tmux a -t dev"))
    screen("second-client", STATUS)
    command("cat /etc/mq")
    screen("write", STATUS, RIGHT)
    seat.key("ctrl", "tab")
    screen("shared", STATUS, RIGHT)
    seat.wait("TMUX_DETACH", prefix("d"))
    screen("left-session")
    seat.key("ctrl", "tab")
    screen("remaining", STATUS, RIGHT)
    start = command("exit")
    seat.wait("TMUX_STOP", start)
    screen("finished")
    print("PASS tmux splits, zoom, windows, detach, Foot restart, cleanup and shared named session")


if __name__ == "__main__":
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "root")
        for file, color, label in [("mp", LEFT, b"  build  "), ("mq", RIGHT, b"  logs  ")]:
            rgb = b";".join(str(c).encode() for c in color)
            (args.root / "etc" / file).write_bytes(b"\033[48;2;" + rgb + b"m" + label + b"\033[0m\r\n")
        boot(args, work, exercise)
