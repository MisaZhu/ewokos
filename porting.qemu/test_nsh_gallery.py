"""Boot the unmodified Gallery and toggle Notifications via the virtio tablet.

Build the 1024 MiB virt kernel and X image with NSH=yes. Pass --output DIR
to retain QEMU screendumps and the serial log. No network or host shares.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent


def image(work, prepare=None, entry="--gallery-test Switch"):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    for name in ("gallery/App.tsx", "gallery/demos/Controls.tsx", "base.js", "runtime.js", "api.js"):
        source = PORT.parent / "system/xwin/apps/nsh/res" / name
        if (root / "apps/nsh/res" / name).read_bytes() != source.read_bytes():
            raise RuntimeError(f"Stale guest {name}, rebuild with NSH=yes")
    if prepare:
        prepare(root / "apps/nsh/res")
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/drivers/xserverd" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    init.write_text(profile.replace(session, "") +
                    '\n@/bin/sleep 4\n@/bin/session -t /dev/tty0 '
                    f'"/apps/nsh/nsh {entry}" /bin/ipcstat\n')
    disk = work / "gallery.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def qmp(proc, name, **arguments):
    if hasattr(proc, "ramfb"):
        proc.ramfb.input(name, arguments)
    message = {"execute": name, "arguments": arguments}
    proc.stdin.write(json.dumps(message) + "\n")
    proc.stdin.flush()
    for line in proc.stdout:
        reply = json.loads(line)
        if "return" in reply:
            return reply["return"]
        if "error" in reply:
            raise RuntimeError(reply["error"])
    raise RuntimeError("QEMU closed the monitor")


def wait_for(proc, log, marker, deadline):
    while time.monotonic() < deadline and proc.poll() is None:
        output = log.read_text(errors="replace") if log.exists() else ""
        if "abort!!" in output or "login:" in output:
            break
        if marker in output:
            return
        time.sleep(0.2)
    raise RuntimeError(f"Missing guest marker {marker}")


def click(proc, x, y):
    qmp(proc, "input-send-event", events=[
        {"type":"abs", "data":{"axis":axis, "value":round(pos*32767/size)}}
        for axis, pos, size in (("x", x, 2560), ("y", y, 1440))])
    time.sleep(0.3)
    for down in (True, False):
        qmp(proc, "input-send-event",
            events=[{"type":"btn", "data":{"button":"left", "down":down}}])
        time.sleep(0.25)


def capture(proc, work, name):
    # Compare pixels in the content pane, excluding the clock and pointer.
    qmp(proc, "screendump", filename=str(work / name), format="png")
    ppm = work / "frame.ppm"
    qmp(proc, "screendump", filename=str(ppm), format="ppm")
    with ppm.open("rb") as f:
        if f.readline().strip() != b"P6" or f.readline().split() != [b"2560", b"1440"]:
            raise RuntimeError("Expected 2560x1440 RGB guest display")
        if f.readline().strip() != b"255":
            raise RuntimeError("Expected 8-bit color")
        data = f.read()
    return b"".join(data[(y*2560+1030)*3:(y*2560+1740)*3] for y in range(380, 1090))


def machine(disk, log, args):
    return [
        "qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
        "-cpu", "max", "-m", str(args.memory), "-smp", "4", "-display", "none",
        "-serial", f"file:{log}", "-qmp", "stdio", "-device", "ramfb",
        "-kernel", PORT / "kernel/kernel8.img",
        "-drive", f"file={disk},format=raw,id=blk0,if=none",
        "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
        "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
        "-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd",
    ]


def run(work, args):
    disk = image(work)
    log = work / "serial.log"
    with subprocess.Popen(machine(disk, log, args), text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            if "QMP" not in json.loads(proc.stdout.readline()):
                raise RuntimeError("No QMP greeting")
            qmp(proc, "qmp_capabilities")
            deadline = time.monotonic() + args.timeout
            wait_for(proc, log, "NSH_GALLERY_READY", deadline)
            wait_for(proc, log, "gallery/demos/Controls.tsx", deadline)
            wait_for(proc, log, "=Notifications", deadline)
            output=log.read_text(errors="replace")
            matches=re.findall(r"(\d+),(\d+)=Notifications(?:\s|$)",output)
            if not args.position and not matches:
                raise RuntimeError("Missing Notifications layout bounds")
            position=args.position or (740+int(matches[-1][0]),367+int(matches[-1][1]))
            time.sleep(2)
            before = capture(proc, work, "before.png")
            for checked in (0, 1):
                click(proc, *position)
                wait_for(proc, log, f"NSH_SWITCH checked={checked}", deadline)
                state = "on" if checked else "off"
                wait_for(proc, log, f"=Notifications: {state}", deadline)
                time.sleep(1)
                after = capture(proc, work, "enabled.png" if checked else "disabled.png")
                if sum(a != b for a, b in zip(before, after)) < 1500:
                    raise RuntimeError("Notifications did not repaint the content pane")
                before = after
            print("NSH_GALLERY_OK")
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            if log.exists():
                print(log.read_text(errors="replace"))
            if args.output:
                args.output.mkdir(parents=True, exist_ok=True)
                for file in [log, *work.glob("*.png")]:
                    if file.exists():
                        shutil.copy2(file, args.output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--position", nargs=2, type=int, metavar=("X", "Y"))
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), parser.parse_args())
