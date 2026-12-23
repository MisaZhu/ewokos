"""P9 application lifecycle on a published image or an isolated disconnect test build."""
import argparse
from functools import partial
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

SERVER = Path(__file__).resolve().parents[1]
PORT = SERVER.parents[3] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import click, qmp

APPS = "files terminal settings images editor calendar network browser media".split()
EMPTY = "P9_USAGE connections=0 windows=0 fds=0 pools=0 maps=0 buffers=0 snapshots=0"


def instrument(sdk, work):
    """Compile the key wrapper into a private copy of the compositor only."""
    source = work / "system/xwin/apps/ewwayd"
    shutil.copytree(SERVER, source, ignore=shutil.ignore_patterns("aarch64", "__pycache__"))
    system = SERVER.parents[2]
    for path in ["platform", "xwin/apps/xapps", "gui/libs/font/include"]:
        (work / "system" / path).parent.mkdir(parents=True, exist_ok=True)
        (work / "system" / path).symlink_to(system / path, target_is_directory=True)
    obj = work / "diagnostics.o"
    subprocess.run(["aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-fPIC", "-O2",
                    "-mno-outline-atomics", "-I", sdk / "include", "-c",
                    "tests/p9-disconnect.c", "-o", obj], cwd=source, check=True)
    binary = work / "ewwayd"
    subprocess.run(["make", "-j6", "ARCH=aarch64", "ARCH_VER=v8", "HW=virt",
                    "BSP_LFLAGS=-lbsp -larch_virt", f"BUILD_DIR={sdk}", f"TASK={binary}",
                    f"LD_BIN=aarch64-none-elf-ld --wrap=shell_key {obj}", binary],
                   cwd=source, check=True, stdout=subprocess.DEVNULL)
    return binary


def scenario(proc, work, _, timeout, *, apps=APPS):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    start = 0

    def read():
        text = serial.read_text(errors="replace")[start:]
        if proc.poll() is not None or re.search(
                r"SHELL_(?:EXEC|FORK)_FAIL|EWWAYD_(?:REJECT|CONNECTION_LIMIT)|WL_NATIVE_FAILED|panic", text):
            raise RuntimeError(text[-1600:])
        return text

    def wait(marker):
        end = time.monotonic() + timeout
        while time.monotonic() < end:
            text = read()
            if marker in text:
                return text
            time.sleep(.05)
        raise TimeoutError(marker)

    def chord(key):
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": k}
                                   for k in ("ctrl", "alt", key)], **{"hold-time": 60})
        time.sleep(.18)

    wait("EWWAYD_READY")
    diagnostics = (work / "diagnostics.o").exists()
    if diagnostics:
        chord("f11")
        wait(EMPTY)
    for action in (["close", "disconnect", "reopen"] if diagnostics else ["close"]):
        for name in apps:
            index = APPS.index(name)
            app = index + 7
            family = "DAILY" if index < 6 else "ONLINE"
            start += len(read())
            click(proc, (94, 20))
            wait("SHELL_MENU 1")
            click(proc, (262 if index < 6 else 52, 490))
            wait("SHELL_PAGE " + ("2" if index < 6 else "3"))
            click(proc, (128, 114 + 54*(index % 6)))
            wait(f"{family}_READY {name}\n")
            mapped = f"SHELL_WINDOW {app} 1 "
            wait(mapped)
            if diagnostics:
                chord("f11")
                info = wait("P9_USAGE ")
                if not re.search(r"P9_USAGE connections=1 windows=1 .*snapshots=[1-9]", info):
                    raise RuntimeError(info[-900:])
            if action == "disconnect":
                chord("f12")
                wait(f"P9_DISCONNECT app={app} ")
                status = 1
            else:
                x, y, width, _ = map(int, re.findall(mapped + r"(\d+) (\d+) (\d+) (\d+)", read())[-1])
                click(proc, (x + width - 12, y - 12))
                status = 0
            wait(f"SHELL_WINDOW {app} 0 ")
            wait(f"{family}_EXIT {name} {status}\n")
            if diagnostics:
                chord("f11")
                wait(EMPTY)
            if read().count(mapped) != 1 or read().count(f"SHELL_LAUNCH {app}\n") != 1:
                raise RuntimeError(f"Unexpected launch count for {name}")
            print("PASS", name, action, flush=True)


if __name__ == "__main__":
    from test_wayland_native import boot, boot_image
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--apps", nargs="+", choices=APPS, default=APPS)
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=40)
    parser.add_argument("--sdk", type=Path, default=PORT.parent / "system/build_aarch64/virt")
    group = parser.add_mutually_exclusive_group(required=True)
    group.add_argument("--image", type=Path, help="Normal close on a snapshot of an unmodified disk")
    group.add_argument("--root", type=Path, help="Temporary root with disconnect and resource counters")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check = partial(scenario, apps=args.apps)
        if args.image:
            boot_image(args, work, check, args.image)
        else:
            args.root = shutil.copytree(args.root, work / "root")
            shutil.copy2(instrument(args.sdk.resolve(), work), args.root / "apps/ewwayd/ewwayd")
            boot(args, work, check)
