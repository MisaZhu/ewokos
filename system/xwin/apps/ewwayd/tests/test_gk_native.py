"""Run Gaokun3 binaries in the native 2560x1440 QEMU profile, using serial pixel counts."""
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


def scenario(proc, work, terminal, timeout):
    from test_desktop import button, qmp
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout

    def wait(pattern):
        while proc.poll() is None and time.monotonic() < deadline:
            data = (work / "serial.log").read_text(errors="replace")
            if any(tag in data for tag in ("SHELL_EXEC_FAIL", "UPSTREAM_FAIL", "WL_NATIVE_FAILED")):
                break
            match = re.search(pattern, data)
            if match:
                return match
            time.sleep(.15)
        raise RuntimeError("Missing " + pattern)

    wait("WL_NATIVE uid=100 xdev=absent")
    wait("SHELL_READY 2560x1440")
    wait("UPSTREAM_KEY_READY")
    # Sample the unobscured surface before letting the selection test proceed.
    wait(r"quad=16000,16000,16000,15\d{3} popup=0")
    qmp(proc, "send-key", keys=[{"type": "qcode", "data": "a"}], **{"hold-time": 180})
    wait("UPSTREAM_SELECTION_OK transfers=2 cancelled=2")
    wait("popup=4608")
    wait("UPSTREAM_POPUP_DESTROY_OK")
    for x, app, pixels in [(1245, "notes", r"notes=\d{5} body=\d{6}"),
                           (1315, "calc", r"calc=\d{5} keys=\d{5}")]:
        qmp(proc, "input-send-event", events=[
            {"type": "abs", "data": {"axis": axis, "value": int((pos+.5)*32768/size)}}
            for axis, pos, size in (("x", x, 2560), ("y", 1390, 1440))])
        time.sleep(.3)
        button(proc, True)
        button(proc, False)
        wait("APP_READY " + app)
        # Re-reading the logical framebuffer must leave a static canvas intact.
        row = wait(r"WL_CAPTURE w=2560 h=1440 .*bar=\d{6} dock=\d{4} .*" +
                   pixels + r".*popup=0").group()
        wait(re.escape(row) + r"[\s\S]*?" + re.escape(row))
        print(row)
    print("PASS native session, upstream selection, popup and two Dock applications")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--port", type=Path, default=HERE.parents[4] / "porting.qemu")
    parser.add_argument("--bin-dir", type=Path, default=HERE.parent / "aarch64/gk-native")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    sys.path.insert(0, str(args.port.resolve()))
    from test_wayland_native import boot
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.port / "system/build_aarch64_wayland", work / "root")
        args.kernel = args.port / "kernel/kernel8.img"
        deploy = args.root / "home/misa/wlnative"
        deploy.mkdir(parents=True, exist_ok=True)
        for binary in ("ewwayd", "waytest"):
            shutil.copy2(args.bin_dir / binary, deploy / binary)
        obj = work / "session.o"
        subprocess.run(["aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-fPIC",
                        "-mno-outline-atomics", "-I", args.sdk / "include", "-c",
                        HERE / "gk-session.c", "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "--start-group", "-lewoksys", "-lc", "-lgloss", "-lopenlibm",
                        "--end-group", "-o", args.root / "apps/ewwayd/ewwayd"], check=True)
        boot(args, work, scenario)


if __name__ == "__main__":
    main()
