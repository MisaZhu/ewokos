"""Exercise independent xdg roles on a single Wayland connection in QEMU."""
import argparse
from functools import partial
import json
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent
PORT = HERE.parents[4] / "porting.qemu"


def exercise(proc, work, _, timeout):
    from test_desktop import qmp
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline and proc.poll() is None:
        data = (work / "serial.log").read_text(errors="replace")
        if "P6_PROTOCOL_FAIL" in data:
            raise RuntimeError("Protocol client failed")
        before, _, after = data.partition("P6_PROTOCOL_ORPHAN_OK")
        if "P6_PROTOCOL_BAD_ACK_REJECTED" in after:
            if ("P6_PROTOCOL_SHARED_OK" not in before or "EWWAYD_REJECT" in before
                    or before.count("event=accept") != 1 or "connections=1 " not in before
                    or "maps=2359296 snapshots=2359296" not in before
                    or "maps=17104896 snapshots=16711680" not in before
                    or "P6_PROTOCOL_FULLSCREEN_OK" not in before
                    or after.count("connections=0 fds=0 maps=0 snapshots=0") != 2
                    or "EWWAYD_REJECT" not in after):
                raise RuntimeError("Missing protocol or resource evidence")
            print("PASS 12 roles on one socket, shared pool, parent teardown, fullscreen, wrong ack")
            return
        time.sleep(.05)
    raise TimeoutError("Missing P6 protocol markers")


def smart(proc, work, _, timeout, *, scale):
    from test_desktop import qmp
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout

    def wait(marker):
        while time.monotonic() < deadline and proc.poll() is None:
            data = (work / "serial.log").read_text(errors="replace")
            if "P6_PROTOCOL_FAIL" in data or "EWWAYD_REJECT" in data:
                raise RuntimeError("Protocol client failed")
            if marker in data:
                return data
            time.sleep(.05)
        raise TimeoutError("Missing " + marker)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": name} for name in names],
            **{"hold-time": 80})
        time.sleep(.25)

    wait(f"WL_DPI scale={scale} ")
    wait("P14_PROTOCOL_MAPPED")
    key("alt", "shift", "2")
    data = wait("P14_PROTOCOL_POPUP")
    if data.count("P14_TILE space=2 mode=3 app=0 ") != 1:
        raise RuntimeError("Expected one tile for parent, modal child and popup")
    key("alt", "1")
    wait("P14_PROTOCOL_HIDDEN")
    key("alt", "2")
    data = wait("P14_PROTOCOL_RESTORED")
    if data.count("event=accept ") != 1 or "P14_SPACE space=2 move=1" not in data:
        raise RuntimeError("Missing same-socket family move")
    print("PASS Smart, one parent tile, modal child, anchored popup, dismissal and focus restore")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT)
    parser.add_argument("--server", type=Path, help="Optional EW_P5_TRACE native ewwayd")
    parser.add_argument("--sdk", required=True, type=Path)
    parser.add_argument("--scale", type=int, choices=(100, 150, 200), default=200, help="Density for --smart")
    parser.add_argument("--smart", action="store_true", help="Test P14 Smart workspace family move and popup")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=60)
    args = parser.parse_args()
    sys.path.insert(0, str(args.port.resolve()))
    from test_wayland_native import boot
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.port / "system/build_aarch64_wayland", work / "root")
        args.kernel = args.port / "kernel/kernel8.img"
        app = args.root / "apps/ewwayd/ewwayd"
        if args.server:
            shutil.copy2(args.server, app)
        if b"P5_RESOURCE" not in app.read_bytes():
            parser.error("Need an EW_P5_TRACE=yes native build, use --server to override")
        app.rename(app.with_name("server"))
        obj = work / "protocol.o"
        subprocess.run(["aarch64-none-elf-gcc", "-std=c99", *([f"-DP14_SMART={args.scale//50-1}"] if args.smart else []),
                        "-D__ewokos__=1", "-fPIC",
                        "-mno-outline-atomics", "-I", args.sdk / "include", "-c",
                        "-I", HERE.parent, HERE / "p6-protocol.c", "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "--start-group", "-lsocket", "-lewoksys", "-lc", "-lgloss",
                        "-lopenlibm", "--end-group", "-o", app], check=True)
        boot(args, work, partial(smart, scale=args.scale) if args.smart else exercise)


if __name__ == "__main__":
    main()
