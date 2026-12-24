"""QEMU smoke test for the native Wayland session.

Build with make -C porting.qemu/system wayland first. --rotate 1 checks a
clockwise panel, --split exercises two logical outputs on one virt ramfb.
Only a temporary copy of display.json is changed.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import button, qmp
from system.wayland_publish import guest_home

PORT = Path(__file__).resolve().parent


def boot(args, work, scenario):
    root = args.root.resolve()
    profile = (root / "etc/init.rd").read_text()
    if "/bin/wlsession" not in profile or any(
            name in profile for name in ("xserverd", "xsession", "xmouse", "vkeybd", "xim_none")):
        raise RuntimeError("Expected the independent Wayland init profile")
    policy = json.loads((root / "etc/cap.json").read_text())["rules"]
    if (not any(rule["cmd"] == "/bin/wlsession" for rule in policy) or
            any(rule["cmd"] == "/apps/ewwayd/ewwayd" for rule in policy)):
        raise RuntimeError("Unexpected compositor capability policy")
    if getattr(args, "rotate", None) is not None or getattr(args, "split", False):
        root = shutil.copytree(root, work / "rootfs")
        config = root / "etc/display.json"
        display = json.loads(config.read_text())
        if args.rotate is not None:
            display["rotate"] = args.rotate
        if args.split:
            display["wayland_split"] = 2
        config.write_text(json.dumps(display))
    disk = work / "wayland.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    guest_home(root, disk, install=True)
    boot_image(args, work, scenario, disk, snapshot=False)


def boot_image(args, work, scenario, disk, *, snapshot=True):
    """Keep writes through guest resets. Only private scratch disks opt out of snapshot mode."""
    log = work / "serial.log"
    disk = str(disk.resolve(strict=True)).replace(",", ",,")
    if snapshot:
        disk += ",snapshot=on"
    accel, cpu = ("hvf", "host") if args.hvf else ("tcg", "max")
    cmd = [
        "qemu-system-aarch64", "-M", f"virt,highmem=on,gic-version=3,accel={accel}",
        "-cpu", cpu, "-m", "1024", "-smp", "4", "-display", "none",
        "-serial", f"file:{log}", "-qmp", "stdio", "-device", "ramfb",
        "-kernel", args.kernel, "-drive", f"file={disk},format=raw,id=blk0,if=none",
        "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
        "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
    ]
    if getattr(args, "http_fixture", False):
        # Only this fixed local responder is reachable from the isolated NIC.
        import shlex
        import sys
        responder = shlex.join([sys.executable, str(PORT / "test_wayland_http.py"), "--respond"])
        nic = "user,id=wltest,restrict=on,guestfwd=tcp:10.0.2.100:80-cmd:" + responder.replace(",", ",,")
        cmd.extend(["-netdev", nic, "-device", "virtio-net-device,netdev=wltest"])
    if getattr(args, "sound", False):
        cmd.extend(["-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd"])
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            scenario(proc, work, None, args.timeout)
        except Exception:
            print(log.read_text(errors="replace")[-4000:])
            if proc.poll() is None:
                qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
            raise
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()
            if args.output:
                args.output.mkdir(parents=True, exist_ok=True)
                for path in [log, *work.glob("*.png")]:
                    if path.exists():
                        shutil.copy2(path, args.output)


def exercise(proc, work, args):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + args.timeout
    display = json.loads((args.root / "etc/display.json").read_text())
    pw, ph = display["width"], display["height"]
    rot = display.get("rotate", 0) if args.rotate is None else args.rotate
    w, h = (ph, pw) if rot % 2 else (pw, ph)
    markers = ["WL_SESSION uid=100 gid=100", "WL_NATIVE uid=100 xdev=absent",
               f"SHELL_READY {w}x{h}", "EWWAYD_READY"]
    split = args.split or display.get("wayland_split") == 2
    left = w//2 if split else w
    markers.append(f"WL_OUTPUT 0 x=0 w={left} h={h}")
    if split:
        markers.append(f"WL_OUTPUT 1 x={left} w={w-left} h={h}")

    def physical(x, y):
        return ((x, y), (pw-1-y, x), (pw-1-x, ph-1-y), (y, ph-1-x))[rot]

    def move(x, y):
        px, py = physical(x, y)
        qmp(proc, "input-send-event", events=[
            {"type": "abs", "data": {"axis": axis, "value": int((pos+.5)*32768/size)}}
            for axis, pos, size in (("x", px, pw), ("y", py, ph))])
        time.sleep(.25)

    def click(x, y):
        move(x, y)
        button(proc, True)
        button(proc, False)

    def pixel(rgb, x, y):
        px, py = physical(x, y)
        i = (py*pw+px)*3
        return rgb[i:i+3]

    def capture(name, check):
        path = work / "frame.ppm"
        while time.monotonic() < deadline:
            time.sleep(.25)
            data = (work / "serial.log").read_text(errors="replace")
            if any(m in data for m in ("WL_SESSION_FAILED", "WL_NATIVE_FAILED",
                                       "SHELL_EXEC_FAIL", "SHELL_FORK_FAIL", "EWWAYD_CLIENT_FAIL")):
                raise RuntimeError("guest reported an error")
            if not all(m in data for m in markers):
                continue
            qmp(proc, "screendump", filename=str(path), format="ppm")
            magic, dims, maximum, frame = path.read_bytes().split(b"\n", 3)
            if (magic, dims, maximum) != (b"P6", f"{pw} {ph}".encode(), b"255"):
                raise RuntimeError("Unexpected ramfb dimensions")
            if check(frame):
                qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
                print(name, flush=True)
                return frame
        raise RuntimeError("Timeout at " + name)

    paper = bytes.fromhex("f7f9fc")
    mid = w//2
    capture("desktop", lambda d: pixel(d, mid, 2) == bytes.fromhex("152539")
            and pixel(d, mid, h-48) == paper and pixel(d, mid, h//2) == bytes.fromhex("101820"))
    click(60, 20)
    markers.append("SHELL_MENU 1")
    capture("menu", lambda d: pixel(d, 230, 118) == paper)
    click(125, 112)
    markers.extend(["APP_READY notes", f"APP_OUTPUT 0 {left} {h}", "APP_ENTER 0"])
    if split:
        markers.extend([f"APP_OUTPUT 1 {w-left} {h}", "APP_ENTER 1"])
    # Active Notes marker and the cream header can only appear after the
    # newly launched client has attached its first buffer.
    notes = capture("notes", lambda d: pixel(d, mid-35, h-24) == bytes.fromhex("246bd3")
                    and d.count(bytes.fromhex("fff1cb")) > 4000)
    qmp(proc, "send-key", keys=[dict(type="qcode", data="a")])
    # The first physical keystroke replaces the Notes placeholder glyphs.
    capture("typed", lambda d: d != notes and d.count(bytes.fromhex("8793a0"))
            < notes.count(bytes.fromhex("8793a0")))
    if split:
        # Notes initially spans the seam. Drag its title into the left output
        # and require both the protocol leave event and the new header pixels.
        title_y = h//2 - 224
        move(mid-160, title_y)
        button(proc, True)
        move(mid-420, title_y)
        button(proc, False)
        markers.append("APP_LEAVE 1")
        capture("left-output", lambda d: pixel(d, mid-480, title_y+20) == bytes.fromhex("fff1cb")
                and pixel(d, mid+40, title_y+20) != bytes.fromhex("fff1cb"))
    print(f"PASS native {w}x{h}, rotation={rot}, logical outputs={2 if split else 1}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=150)
    parser.add_argument("--rotate", type=int, choices=range(4))
    parser.add_argument("--split", action="store_true")
    opts = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        boot(opts, Path(tmp), lambda proc, work, _terminal, _timeout: exercise(proc, work, opts))
