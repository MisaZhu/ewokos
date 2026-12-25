"""Exercise btop under Foot and in a live resized tmux pane on a private guest disk."""
from pathlib import Path
import shutil
import subprocess
import tempfile
import os
import time

from test_desktop import H, W, qmp
from test_wayland_native import PORT, boot
from test_wayland_p17_keys import Seat, arguments

CPU, MEM, NET, PROC, SELECTED, TMUX = ("58d6cb", "81b9ff", "bf99ff", "98db86", "25465c", "00cd00")


def install_probe(root):
    sdk = PORT.parent / "system/build_aarch64/virt"
    app = PORT.parent / "system/basic/bin/btop"
    objects = []
    for source in (app / "tests/data_io.c", app / "data.c"):
        obj = root.parent / (source.stem + ".o")
        subprocess.run(["aarch64-none-elf-gcc", "-march=armv8-a", "-mno-outline-atomics", "-O2",
                        "-std=c99", "-D__ewokos__=1", "-Wall", "-Wextra", "-Werror", "-I", app,
                        "-I", sdk / "include", "-c", source, "-o", obj], check=True)
        objects.append(obj)
    subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", *objects, "-o", root / "bin/bio",
                    "-L", sdk / "lib", "-lsocket", "--start-group", "-lewoksys", "-lc", "-lgloss",
                    "-lopenlibm", "--end-group"], check=True)


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    start = seat.key("alt", "ret")
    seat.wait("FOOT_START backend=ewokos", start)
    seat.wait("P18_PTY rows=21 cols=126 verified=1 slot=0", start)
    time.sleep(.6)

    def command(text):
        for c in text:
            if c == "&":
                seat.key("shift", "7")
            else:
                seat.key({" ": "spc", "-": "minus"}.get(c, c))
        return seat.key("ret")

    def capture():
        path = work / "screen.ppm"
        seat.log()
        qmp(proc, "screendump", filename=str(path), format="ppm")
        pixels = path.read_bytes().split(b"\n", 3)[3]
        if len(pixels) != W * H * 3:
            raise RuntimeError("Unexpected framebuffer dimensions")
        return pixels[3 * W * 292:3 * W * 1216]

    def screen(name, colors, absent=()):
        deadline = time.monotonic() + min(timeout, 8)
        while True:
            time.sleep(.25)
            area = capture()
            visible = {color for color in colors + absent if area.count(bytes.fromhex(color)) > 8}
            if visible == set(colors):
                seat.shot(name)
                return area
            if time.monotonic() >= deadline:
                raise RuntimeError(f"{name} unexpected panel colors {visible}")

    def prefix(*keys):
        seat.key("ctrl", "b")
        seat.key(*keys)
        time.sleep(.5)

    def ready(cols):
        match = seat.wait(rf"BTOP_READY rows=\d+ cols={cols} cores=4 count=(\d+)", command("btop"))
        if int(match[0]) < 5:
            raise RuntimeError("Process snapshot too small")

    for probe in (["bio", "bio http"] if args.test_http else ["bio"]):
        result, = seat.wait(r"BTOP_IO_(PASS|FAIL)", command(probe))
        if result != "PASS":
            raise RuntimeError(f"Guest file or network probe failed: {probe}")
    # Create a single disposable target inside the guest for the confirmation test.
    command("sleep 120 &")
    ready(126)
    panels = (CPU, MEM, NET, PROC, SELECTED)
    first = screen("initial", panels)
    time.sleep(2.4)
    if first == screen("dashboard", panels):
        raise RuntimeError("Dashboard did not refresh")
    seat.key("1")
    hidden = screen("cpu-hidden", (MEM, NET, PROC))
    if hidden[:3 * W * 44].count(bytes.fromhex(CPU)) > 8:
        raise RuntimeError("CPU panel is still visible")
    seat.key("1")
    seat.key("down")
    seat.key("right")
    seat.key("r")
    seat.key("e")
    seat.shot("tree")
    seat.key("e")
    seat.key("f")
    command("sleep")
    screen("filtered", (PROC, SELECTED))
    seat.key("ret")
    seat.shot("detail")
    seat.key("ret")
    seat.key("k")
    seat.shot("confirm")
    seat.key("n")
    if "BTOP_KILL" in seat.log()[start:]:
        raise RuntimeError("Cancellation sent a signal")
    seat.key("k")
    seat.wait("BTOP_KILL pid=", seat.key("y"))
    seat.key("delete")
    seat.key("h")
    seat.shot("help")
    seat.key("esc")
    seat.key("u")
    seat.shot("pause")
    frozen = capture()
    time.sleep(1.3)
    if frozen != capture():
        raise RuntimeError("Pause did not freeze btop")
    seat.key("u")
    screen("resumed", panels)
    seat.wait("BTOP_EXIT status=0", seat.key("q"))
    screen("shell", (), (CPU, SELECTED))
    seat.wait("TMUX_ATTACH", command("tmux"))
    time.sleep(.6)
    prefix("shift", "5")
    ready(62)
    time.sleep(1.4)
    screen("split", (CPU, PROC, TMUX))
    prefix("z")
    screen("zoom", panels + (TMUX,))
    prefix("z")
    screen("restored", (CPU, PROC, TMUX))
    seat.wait("BTOP_EXIT status=0", seat.key("ctrl", "c"))
    screen("pane-shell", (TMUX,), (CPU, SELECTED))
    seat.wait("TMUX_STOP", command("tmux kill-server"))
    print("PASS btop sampling, panel toggle, process actions, PTY restoration and tmux resize")


if __name__ == "__main__":
    args = arguments()
    args.test_http = os.getenv("BTOP_TEST_HTTP") == "1"
    with tempfile.TemporaryDirectory() as tmp:
        args.root = shutil.copytree(args.root, Path(tmp) / "root")
        install_probe(args.root)
        # Static IP only inside the private fixture. Avoid waiting for DHCP.
        init = args.root / "etc/init.rd"
        net = "/drivers/netd /dev/net0 /dev/eth0"
        init.write_text(init.read_text().replace(net + "\n", net + " 10.0.2.15 255.255.255.0 10.0.2.2\n"))
        args.http_fixture = True  # restricted user network, no external routes
        boot(args, Path(tmp), exercise)
