"""Exercise the Misa desktop with a real virtio pointer and keyboard.

Build porting.qemu's AArch64 virt kernel and X system first. The default
2560x1440 desktop is copied to a temporary ext3 image. No host shares,
network, optional applications or Python imaging packages are required.
Use --output DIR for visual checkpoints and the serial log.
"""

import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time


PORT = Path(__file__).resolve().parent
W, H = 2560, 1440


def terminal_position(root):
    # The Dock omits missing apps and reserves 20 pixels for the divider.
    entries = json.loads((root / "usr/x/xlauncher/dock.json").read_text())["apps"]
    apps = [e for e in entries if (root / "apps" / e["app"] / e["app"]).is_file()]
    index = [e["app"] for e in apps].index("xterm")
    divider = next((i for i, e in enumerate(apps) if e.get("separator")), None)
    x = W // 2 + 100 * index + 50 - 50 * len(apps)
    if divider:
        x += -10 if index < divider else 10
    return x, H - 60


def qmp(proc, name, **arguments):
    if hasattr(proc, "ramfb"):
        proc.ramfb.input(name, arguments)
    proc.stdin.write(json.dumps({"execute": name, "arguments": arguments}) + "\n")
    proc.stdin.flush()
    for line in proc.stdout:
        reply = json.loads(line)
        if "return" in reply:
            return reply["return"]
        if "error" in reply:
            raise RuntimeError(reply["error"])
    raise RuntimeError("QEMU closed the monitor")


def move(proc, x, y):
    qmp(proc, "input-send-event", events=[
        {"type": "abs", "data": {"axis": axis, "value": round(pos * 32767 / size)}}
        for axis, pos, size in (("x", x, W), ("y", y, H))])
    time.sleep(0.3)


def button(proc, down):
    qmp(proc, "input-send-event", events=[
        {"type": "btn", "data": {"button": "left", "down": down}}])
    time.sleep(0.3)


def click(proc, point):
    move(proc, *point)
    button(proc, True)
    button(proc, False)
    move(proc, 2100, 910)


def drag(proc, control, x):
    # Hold on a clear part of the title strip, away from all three buttons.
    move(proc, control[0] + 300, control[1])
    button(proc, True)
    move(proc, 980, 300)
    move(proc, x, 560)


def pixel(data, x, y):
    pos = (y * W + x) * 3
    return data[pos:pos+3]


def controls(data):
    # A row of red, yellow and green identifies the focused terminal.
    # Infer its position instead of assuming a specific launch location.
    start = W * 40 * 3
    while True:
        i = data.find(b"\xff\xbd\x39" * 6, start, W * H * 3)
        if i == -1:
            return None
        start = i + 3
        if i % 3:
            continue
        y, x = divmod(i // 3, W)
        x += 3
        if (28 <= x < W-28 and pixel(data, x - 28, y) == b"\xff\x5c\x59" and
                pixel(data, x + 28, y) == b"\x27\xc6\x5b"):
            return x, y + 7


def start_desktop(proc, work, terminal, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout

    def checkpoint(name, matches):
        path = work / "frame.ppm"
        while time.monotonic() < deadline:
            time.sleep(0.5)
            qmp(proc, "screendump", filename=str(path), format="ppm")
            with path.open("rb") as f:
                if (f.readline().strip(), f.readline().split(), f.readline().strip()) != (
                        b"P6", [b"2560", b"1440"], b"255"):
                    # ramfb can expose a temporary low resolution at boot.
                    if name == "dock":
                        continue
                    raise RuntimeError("Expected 2560x1440 RGB guest display")
                data = f.read()
            if len(data) == W * H * 3 and matches(data):
                qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")
                print(name, controls(data), flush=True)
                return data
        qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
        raise RuntimeError("Desktop did not reach " + name)

    def dock_ready(data):
        x, y = terminal
        # The terminal icon has a white prompt on a dark tile.
        samples = [pixel(data, x + i, y + j)
                   for i in range(-28, 28, 2) for j in range(-24, 24, 2)]
        return (sum(min(p) > 205 for p in samples) > 6 and
                sum(max(p) < 75 for p in samples) > 300)

    return checkpoint, checkpoint("dock", dock_ready)


def run_desktop(proc, work, terminal, timeout):
    checkpoint, desktop = start_desktop(proc, work, terminal, timeout)
    click(proc, terminal)
    opened = checkpoint("open", controls)
    drag(proc, controls(opened), 4)

    # Check both the preview and its removal on release.
    def preview(frame, x):
        return sum(pixel(frame, x, y)[2] > 190 for y in range(400, 1100, 20)) > 28

    checkpoint("preview", lambda d: preview(d, 12))
    button(proc, False)

    def pane(data, x):
        return [pixel(data, x, y) for y in range(410, 1200, 20)]

    def left_half(data):
        point = controls(data)
        return (point and 50 < point[0] < 72 and 64 < point[1] < 85 and
                pane(data, 1210) != pane(desktop, 1210) and
                pane(data, 1340) == pane(desktop, 1340) and
                not preview(data, 12) and not preview(data, W - 13))

    left = checkpoint("left", left_half)
    drag(proc, controls(left), W - 4)
    checkpoint("right-preview", lambda d: preview(d, W - 13))
    qmp(proc, "send-key", keys=[{"type": "qcode", "data": "esc"}])
    checkpoint("cancel", left_half)
    button(proc, False)
    cancelled = checkpoint("after-release", left_half)
    click(proc, controls(cancelled))
    checkpoint("minimized", lambda d: not controls(d) and pane(d, 680) == pane(desktop, 680))
    click(proc, terminal)
    checkpoint("restored", left_half)
    print("DESKTOP_OK")


def run(args, work, scenario=run_desktop):
    root = args.root.resolve()
    terminal = terminal_position(root)
    disk, log = work / "desktop.img", work / "serial.log"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    accel, cpu = ("hvf", "host") if args.hvf else ("tcg", "max")
    cmd = [
        "qemu-system-aarch64", "-M", f"virt,highmem=on,gic-version=3,accel={accel}",
        "-cpu", cpu, "-m", "1024", "-smp", "4", "-display", "none",
        "-serial", f"file:{log}", "-qmp", "stdio", "-device", "ramfb",
        "-kernel", args.kernel, "-drive", f"file={disk},format=raw,id=blk0,if=none",
        "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
        "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
        "-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd",
    ]
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            scenario(proc, work, terminal, args.timeout)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            if args.output:
                args.output.mkdir(parents=True, exist_ok=True)
                for file in [log, *work.glob("*.png")]:
                    if file.exists():
                        shutil.copy2(file, args.output)


def main(scenario=run_desktop, description=__doc__):
    parser = argparse.ArgumentParser(description=description)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp), scenario)


if __name__ == "__main__":
    main()
