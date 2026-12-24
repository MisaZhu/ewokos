"""Cross-process libwayland data-device test in a temporary Wayland root."""
import argparse
import json
from pathlib import Path
import secrets
import shutil
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import qmp, run, move, button, click, W
from test_p8_lock import set_password


def scenario(proc, work, _, timeout):
    assert "QMP" in json.loads(proc.stdout.readline())
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    deadline = time.monotonic() + timeout

    def wait(marker):
        while time.monotonic() < deadline and proc.poll() is None:
            data = serial.read_text(errors="replace")
            if "EWWAYD_REJECT" in data or "UPSTREAM_FAIL" in data:
                raise RuntimeError(data[-1800:])
            if marker in data:
                return data
            time.sleep(.06)
        raise TimeoutError(marker + "\n" + serial.read_text(errors="replace")[-1600:])

    def key(*codes):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=c) for c in codes],
            **{"hold-time": 70})
        time.sleep(.23)

    wait("P9_READY 1")
    wait("P9_READY 2")
    frame = work / "mapped.ppm"
    # wl_display_roundtrip confirms the request, not the scanout. Wait
    # for both clients and every transformed row in one presented frame.
    def position(pixels, color):
        pos = pixels.index(bytes.fromhex(color)*180)
        y, x = divmod(pos//3, W)
        return x+156, y+100

    until = min(deadline, time.monotonic()+5)
    stripe = bytes.fromhex("18bad0"+"6554ce"*24+"18bad0")
    while time.monotonic() < until:
        qmp(proc, "screendump", filename=str(frame))
        pixels = frame.read_bytes().split(b"\n", 3)[3]
        try:
            src = position(pixels, "18bad0")
            dst = position(pixels, "fd8050")
        except ValueError:
            time.sleep(.1)
            continue
        start = ((src[1]-100+40)*W+src[0]-156+23)*3
        if all(pixels[i:i+len(stripe)] == stripe for i in range(start, start+16*W*3, W*3)):
            break
        time.sleep(.1)
    else:
        raise RuntimeError("Wrong buffer transform or surface scale")
    click(proc, src)
    key("a")
    wait("P9_OWNER")
    click(proc, dst)
    wait("P9_MULTI_MIME_OK")

    def start(attempt):
        move(proc, *src)
        button(proc, True)
        wait(f"P9_DRAG {attempt}")
        move(proc, *dst)
        if attempt < 4:
            wait(f"P9_ACCEPTED {attempt}")

    start(1)
    move(proc, dst[0]+42, dst[1]+20)
    wait("P9_MOTION")

    def icon_visible(visible):
        until = time.monotonic()+4
        while time.monotonic()<until:
            qmp(proc, "screendump", filename=str(frame))
            data = frame.read_bytes().split(b"\n", 3)[3]
            start = ((dst[1]+20+32)*W+dst[0]+42+27)*3
            if (data[start:start+20*3] == bytes.fromhex("ea35aa")*20) == visible:
                return
            time.sleep(.12)
        raise RuntimeError("Unexpected drag icon state")

    icon_visible(True)
    button(proc, False)
    for m in ("P9_PERFORMED", "P9_URI_OK", "P9_FINISHED"):
        wait(m+" 1")
    icon_visible(False)
    start(2)
    button(proc, False)
    for m in ("P9_PERFORMED", "P9_URI_OK", "P9_FINISHED"):
        wait(m+" 2")
    start(3)
    key("ctrl", "alt", "l")
    wait("WL_LOCKED")
    wait("P9_CANCELLED 3")
    button(proc, False)
    key("a")
    key("esc")
    for c in password:
        key(c)
    key("ret")
    wait("WL_UNLOCKED")
    start(4)
    wait("P9_SINK_DISCONNECT")
    button(proc, False)
    wait("P9_CANCELLED 4")
    data = wait("P9_RELEASE_OK")
    if "P5_RESOURCE" in data:
        data = wait("connections=0 fds=0 maps=0 snapshots=0")
        if data.count("event=released") != 2:
            raise RuntimeError("Unexpected client/resource lifetime")
    if data.count("P9_SENT ") != 4 or data.count("P9_FINISHED") != 2:
        raise RuntimeError("Extra transfer or completed drag")
    print("PASS upstream compositor v4 scale/rotation, seat v4, output v2, data v3, 3 MIME types, COPY/MOVE, drag icon, lock, stale offers, disconnect")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--server", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "root")
        password = "".join(secrets.choice("qwertyuiop") for _ in range(5))
        set_password(args.root, password)
        original = args.root / "apps/ewwayd/ewwayd"
        shutil.copy2(args.server or original, original.with_name("ewwayd-real"))
        shutil.copy2(args.binary, original)
        shutil.copy2(args.binary, args.root / "bin/waytest")
        (args.root / "bin/waytest-data").touch()
        run(args, work, scenario)
