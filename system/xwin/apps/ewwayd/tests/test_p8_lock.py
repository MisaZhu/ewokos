"""Private QEMU user session, startup login and seat isolation tests."""
import argparse
import hashlib
import json
from pathlib import Path
import secrets
import shutil
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import W, H, qmp, click
from test_wayland_native import boot


def set_password(root, password):
    passwd = root / "etc/passwd"
    lines = passwd.read_text().splitlines()
    for i, entry in enumerate(lines):
        if entry.startswith("misa:"):
            lines[i] = entry.rsplit(":", 1)[0] + ":" + hashlib.md5(password.encode()).hexdigest()
            break
    else:
        raise RuntimeError("No session account in test image")
    passwd.write_text("\n".join(lines)+"\n")


def no_password(proc, work, _, timeout):
    """sessiond must reject blank credentials before locking is allowed."""
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic()+timeout
    log = work / "serial.log"
    while time.monotonic()<deadline and proc.poll() is None:
        data = log.read_text(errors="replace")
        if "WL_LOCK_UNAVAILABLE" in data:
            time.sleep(.5)
            data = log.read_text(errors="replace")
            if any(v in data for v in ("EWWAYD_READY", "WL_LOCKED", "WL_UNLOCKED")):
                raise RuntimeError("Unusable login reached interactive state")
            print("PASS required login refused a passwordless session")
            return
        time.sleep(.1)
    raise TimeoutError("Missing WL_LOCK_UNAVAILABLE")


def exercise(proc, work, _, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    log = work / "serial.log"
    deadline = time.monotonic() + timeout

    def wait(marker, count=1):
        while time.monotonic() < deadline and proc.poll() is None:
            data = log.read_text(errors="replace")
            if any(s in data for s in ("EWWAYD_REJECT", "WL_LOCK_UNAVAILABLE", "APP_READY calc")):
                raise RuntimeError("Session failure or lock bypass")
            if data.count(marker) >= count:
                return
            time.sleep(.08)
        raise TimeoutError(marker)

    def key(*keys):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=v) for v in keys], **{"hold-time":70})
        time.sleep(.22)

    def image(name):
        time.sleep(.3)
        frame = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(frame))
        qmp(proc, "screendump", filename=str(work / (name+".png")), format="png")
        _, size, _, pixels = frame.read_bytes().split(b"\n", 3)
        if size != f"{W} {H}".encode():
            raise RuntimeError("Unexpected dimensions")
        return pixels

    def line(rgb):
        x, y = W//2-398, H//2-212
        return b"".join(rgb[(row*W+x+16)*3:(row*W+x+208)*3] for row in range(y+68, y+101))

    wait("WL_LOCKED")
    wait("EWWAYD_READY")
    initial = image("login")
    if initial[0:3] != bytes.fromhex("101a2c"):
        raise RuntimeError("Missing login overlay")
    key("f3")
    key("x")
    key("ret")
    wait("WL_LOCK_DENIED")
    time.sleep(1.1)
    for v in password:
        key(v)
    key("ret")
    wait("WL_UNLOCKED")
    key("f2")
    wait("APP_READY notes")
    empty = line(image("empty"))
    key("a")
    edited = line(image("typed"))
    if edited == empty:
        raise RuntimeError("Missing typed text")
    key("ctrl", "alt", "l")
    wait("WL_LOCKED", 2)
    key("f3")
    key("ctrl", "c")
    key("ctrl", "v")
    key("alt", "tab")
    key("ctrl", "alt", "k")
    key("ctrl", "spc")
    click(proc, (W-65, 20))   # P7 soft keyboard
    click(proc, (W-280, 20))  # P8 control center
    click(proc, (W//2+35, H-50))
    click(proc, (W//2-398+548, H//2-224))
    key("x")
    key("ret")
    wait("WL_LOCK_DENIED", 2)
    denied = image("denied")
    if denied[0:3] != initial[0:3] or line(denied) == edited:
        raise RuntimeError("Content visible while locked")
    time.sleep(1.1)
    # Exercise the same on-screen keys as a single-finger tap.
    left, top = (W-13*58)//2, (H-5*50+132)//2
    for v in password:
        click(proc, (left+58*("qwertyuiop".index(v))+29, top+75))
    click(proc, (left+58*11, top+225))
    wait("WL_UNLOCKED", 2)
    if line(image("restored")) != edited:
        raise RuntimeError("Text changed while locked")
    key("backspace")
    if line(image("checked")) != empty:
        raise RuntimeError("Focus not restored")
    data = log.read_text(errors="replace")
    if password in data or any(v in data for v in ("APP_PASTE", "APP_COPY", "APP_READY calc", "WL_CLOSE",
                                                    "SHELL_PANEL 1", "IME_MODE 1")):
        raise RuntimeError("Unexpected client input or password disclosure")
    print("PASS login, invalid passwords, lock isolation, software keyboard, focus and text restoration")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--server", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--no-password", action="store_true")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=60)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "root")
        if args.server:
            shutil.copy2(args.server, args.root / "apps/ewwayd/ewwayd")
        config = args.root / "etc/display.json"
        config.write_text(json.dumps(dict(json.loads(config.read_text()),
                                          wayland_login=1, wayland_scale=100, rotate=0)))
        password = "".join(secrets.choice("qwertyuiop") for _ in range(6))
        set_password(args.root, "" if args.no_password else password)
        boot(args, work, no_password if args.no_password else exercise)
