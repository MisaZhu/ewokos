"""Run twelve independent libewwl clients against an EW_P5_TRACE native compositor."""
import argparse
import json
from pathlib import Path
import re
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
        if any(mark in data for mark in ("MANY_FAIL", "EWWAYD_REJECT", "event=timeout", "event=limit")):
            raise RuntimeError("Guest error")
        before, marker, after = data.partition("MANY_READY")
        if marker and after.count("MANY_CLOSED") == 12 and after.count("event=released") == 12:
            frames = re.findall(r"MANY_FRAME slot=(\d+) pid=(\d+)", before)
            closes = re.findall(r"MANY_CLOSED slot=(\d+) pid=(\d+)", after)
            if (len({p for _, p in frames}) != 12 or len({i for i, _ in frames}) != 12
                    or sorted(frames) != sorted(closes)):
                raise RuntimeError("Missing client or frame")
            if ("event=drop" in before or "connections=12 " not in before or
                    "snapshots=1843200" not in before or
                    not re.search(r"event=released uuid=\d+ connections=0 fds=0 maps=0 snapshots=0", after)):
                raise RuntimeError("Incomplete occupancy or resource recovery")
            print("PASS 12 simultaneous processes, 12 frames, connections/fds/maps/snapshots returned to zero")
            return
        time.sleep(.05)
    raise TimeoutError("Missing guest markers or EW_P5_TRACE disabled")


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
        obj = work / "many.o"
        subprocess.run(["aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-fPIC",
                        "-mno-outline-atomics", "-I", args.sdk / "include", "-c",
                        HERE / "p5-many.c", "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "--start-group", "-lewwl", "-lsocket", "-lewoksys", "-lc", "-lgloss",
                        "-lopenlibm", "--end-group", "-o", app], check=True)
        boot(args, work, exercise)


if __name__ == "__main__":
    main()
