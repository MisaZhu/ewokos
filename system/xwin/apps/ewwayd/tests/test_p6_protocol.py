"""Exercise independent xdg roles on a single Wayland connection in QEMU."""
import argparse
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


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT)
    parser.add_argument("--server", type=Path, help="Optional EW_P5_TRACE native ewwayd")
    parser.add_argument("--sdk", required=True, type=Path)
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
        subprocess.run(["aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-fPIC",
                        "-mno-outline-atomics", "-I", args.sdk / "include", "-c",
                        "-I", HERE.parent, HERE / "p6-protocol.c", "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "--start-group", "-lsocket", "-lewoksys", "-lc", "-lgloss",
                        "-lopenlibm", "--end-group", "-o", app], check=True)
        boot(args, work, exercise)


if __name__ == "__main__":
    main()
