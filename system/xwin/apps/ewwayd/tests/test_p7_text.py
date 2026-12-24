"""Verify P7 UTF-8 events and stale edit-context rejection in a disposable VM."""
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
    from test_desktop import qmp, click, W, H
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("No QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout

    def wait(marker):
        while time.monotonic() < deadline and proc.poll() is None:
            data = (work / "serial.log").read_text(errors="replace")
            if "P7_TEXT_FAIL" in data or "EWWAYD_REJECT" in data:
                raise RuntimeError("Text client failed")
            if marker in data:
                return
            time.sleep(.05)
        raise TimeoutError("Missing " + marker)

    def key(*names):
        qmp(proc, "send-key", keys=[{"type":"qcode", "data":v} for v in names], **{"hold-time":80})
        time.sleep(.24)

    def tap(i, j):
        click(proc, (W//2-360+72*i+36, H-12-260+52*j+26))

    wait("P7_TEXT_READY")
    key("shift", "a")
    click(proc, (W-65, 20))
    tap(8, 3)  # e acute
    tap(0, 4)  # Pinyin
    for i, j in [(1, 3), (5, 2), (8, 1), (6, 3), (4, 2)]:
        tap(i, j)
    click(proc, (W//2-180, H-304))
    tap(9, 3)  # smile
    tap(9, 2)  # delete
    tap(8, 4)  # enter
    wait("P7_TEXT_UTF8_OK")
    key("n")
    key("i")
    wait("P7_TEXT_FIELD_OK")
    for k in "hao":
        key(k)
    wait("P7_TEXT_REFOCUSED")
    key("ctrl", "spc")
    key("x")
    wait("P7_TEXT_PASS")
    print("PASS physical keys, UTF-8, soft keyboard, preedit, field and focus tokens")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", type=Path, default=PORT)
    parser.add_argument("--server", type=Path, help="Optional P7 native ewwayd")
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
        app.rename(app.with_name("server"))
        obj = work / "protocol.o"
        subprocess.run(["aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-fPIC",
                        "-mno-outline-atomics", "-I", args.sdk / "include", "-c",
                        "-I", HERE.parent, HERE / "p7-text.c", "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "--start-group", "-lsocket", "-lewoksys", "-lc", "-lgloss",
                        "-lopenlibm", "--end-group", "-o", app], check=True)
        boot(args, work, exercise)


if __name__ == "__main__":
    main()
