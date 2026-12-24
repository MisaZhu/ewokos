"""P21 desktop palettes, TOML and component gallery on a private QEMU disk."""
from pathlib import Path
import subprocess
import tempfile
import time

from test_desktop import W, H, click, move, qmp
from test_wayland_native import boot_image, guest_home
from test_wayland_p17_keys import Seat, arguments


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    seat.wait("P16_INIT theme=forest config=0")
    seat.wait(r"P15_FRAME epoch=\d+ overlay=8 ", seat.key("alt", "spc"))
    for char in "settings":
        seat.key(char)
    seat.wait("P11_READY key=settings ", seat.key("ret"))
    seat.wait("P16_APP key=settings id=4 preview=0 ")
    x, y, w, h = map(int, seat.wait(r"P14_COMMIT app=10 x=(\d+) y=(\d+) w=(\d+) h=(\d+)"))

    def tap(a, b):
        start = len(seat.log())
        click(proc, (x + 2*a, y + 2*b))
        time.sleep(.32)
        return start

    def region():
        path = work / "palette.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != 3 * W * H:
            raise RuntimeError("Unexpected screen resolution")
        return b"".join(data[3*(row*W+x):3*(row*W+x+w)] for row in range(y, y+h))

    def verify(bg, accent):
        pixels = region()
        if pixels.count(bytes.fromhex(bg)) < w*h//3 or pixels.count(bytes.fromhex(accent)) < 1000:
            raise RuntimeError(f"Incorrect Settings surface or action colour {bg}/{accent}")

    def command(a, b, op, arg, selected, preview):
        start = tap(a, b)
        seat.wait(f"P16_SETTINGS {op} id={arg} ok=1", start)
        seat.wait(f"P16_APP key=settings id={selected} preview={preview} ", start)
        time.sleep(.22)

    seat.shot("settings")
    # Each preview is a real click inside the currently visible client.
    themes = [(4,"forest","171e1a","9ccfa6"), (5,"tokyo","1a1b26","7aa2f7"),
              (6,"mocha","1e1e2e","cba6f7"), (7,"gruvbox","282828","fabd2f"),
              (8,"nord","2e3440","88c0d0"), (0,"light","f6f8fc","2462be"),
              (3,"contrast","000000","ffff00"), (9,"import","101010","d7eabc")]
    for index, name, bg, accent in themes:
        command(314+((w//2-250)//5)*(index%5), 112+90*(index//5), "preview", index, index, 1)
        verify(bg, accent)
        seat.shot(name)
    command(w//2-148, 34, "cancel", 0, 4, 0)
    verify("171e1a", "9ccfa6")
    tap(194, 34)
    seat.shot("controls")
    controls = region()

    def strip(data, left, top, right, bottom):
        return b"".join(data[3*(row*w+left*2):3*(row*w+right*2)] for row in range(top*2, bottom*2))

    # Assert text and surface independently. A white control background
    # can otherwise pass a test that only counts correctly tinted labels.
    for name, center in [("switch", 268), ("checkbox", 324), ("radio", 380)]:
        row = strip(controls, 16, center-14, 190, center+14)
        if row.count(bytes.fromhex("202a24")) < 7000 or row.count(bytes.fromhex("e4ede6")) < 30:
            raise RuntimeError(f"Incorrect {name} panel or label contrast")
    move(proc, x+w//2, y+172)
    seat.shot("hover")
    tabs = strip(region(), 12, 60, w//2-12, 114)
    if tabs.count(bytes.fromhex("a2b3a7")) < 500:
        raise RuntimeError("Missing hovered tab outline")
    move(proc, x+80, y+1040)
    # P30 begins with the first focusable item, including the close button.
    # Verify each actual target and the disappearance of the previous ring.
    def focus_order(name, expected, *keys):
        seat.key(*keys)
        seat.shot(name)
        image = region()
        regions = [strip(image, w//2-56, 12, w//2-12, 56)]
        for i in range(3):
            regions.append(strip(image, 12+i*(w//2-24)//3, 60,
                                 12+(i+1)*(w//2-24)//3, 114))
        counts = [r.count(bytes.fromhex("a7d9ae")) for r in regions]
        if counts[expected] < 500 or any(n > 100 for i, n in enumerate(counts) if i != expected):
            raise RuntimeError(f"Unexpected keyboard focus for {name}: {counts}")

    focus_order("focus-close", 0, "tab")
    focus_order("focus-controls", 1, "tab")
    focus_order("focus", 2, "tab")
    focus_order("focus-reverse", 1, "shift", "tab")
    tap(w//4, 86)
    seat.shot("lists")
    lists = region()
    tap(5*w//12, 86)
    seat.shot("search")
    search = region()
    for a, b in [(controls, lists), (lists, search), (controls, search)]:
        if sum(i != j for i, j in zip(a, b)) < 10000:
            raise RuntimeError("Gallery did not change pages")
    if seat.log().count("P11_START key=settings\n") != 1:
        raise RuntimeError("Settings remapped during palette changes")
    print("PASS P21 six themes, high contrast, imported colours, cancel and three live Gallery pages")


if __name__ == "__main__":
    args = arguments()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        disk = work/"image"
        subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                        "-d", args.root, disk, "512M"], check=True)
        owner = guest_home(args.root, disk, install=True)
        (work/"colors.toml").write_text('background = "#101010"\nforeground = "#f0f0f0"\n'
            'accent = "#d7eabc"\nselection_background = "#686868"\nselection_foreground = "#ffffff"\n')
        directory = "/home/misa/.config"
        prefs = directory+"/ewdesktop"
        filename = prefs+"/colors.toml"
        commands = [f"mkdir {directory}", f"mkdir {prefs}", f"write colors.toml {filename}"]
        for path in [directory, prefs, filename]:
            for field in ["uid", "gid"]:
                commands.append(f"set_inode_field {path} {field} {owner[field]}")
        subprocess.run(["debugfs", "-w", "-f", "-", disk], input="\n".join(commands)+"\n",
                       cwd=work, text=True, check=True)
        boot_image(args, work, exercise, disk)
