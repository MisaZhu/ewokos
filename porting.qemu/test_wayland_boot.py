"""Run the foreground P10 launcher on a private virtual Wayland disk."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time
from test_wayland_native import PORT, boot_image, guest_home


def test(args, work, case):
    root = shutil.copytree(args.root, work / "root")
    source = PORT.parent / "system/xwin/apps/ewwayd"
    marker = work / "mark.c"
    marker.write_text('#include <ewoksys/klog.h>\nint main(void){klog("WL_MISA_NEXT\\n");return 0;}\n')
    stuck = work / "stuck.c"
    stuck.write_text('#include <unistd.h>\nint main(void){for(;;)usleep(100000); }\n')
    for src, name in ((source / "wlsession.c", "wlsession"), (marker, "wlmark"), (stuck, "wlstuck")):
        obj = work / (name + ".o")
        subprocess.run(["aarch64-none-elf-gcc", "-march=armv8-a", "-mno-outline-atomics",
                        "-O2", "-DWL_P10_BOOT", "-DWL_BOOT_VIRT", "-std=c99", "-D__ewokos__=1",
                        "-Wall", "-Wextra", "-Werror", "-I", args.sdk / "include",
                        "-I", source / "tests/gaokun3", "-c", src, "-o", obj], check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-o", root / "bin" / name,
                        "-L", args.sdk / "lib", "--start-group", "-lsocket", "-lewoksys", "-lc",
                        "-lgloss", "-lopenlibm", "--end-group"], check=True)
    profile = root / "etc/init.rd"
    original = profile.read_text()
    old = "@/bin/bgrun /bin/wlsession"
    if original.count(old) != 1:
        raise ValueError("Expected independent Wayland rootfs")
    profile.write_text(original.replace(old, "@/bin/wlsession\n@/bin/wlmark"))
    if case == "hung":
        shutil.copy2(root / "bin/wlstuck", root / "apps/ewwayd/ewwayd")
    if case == "missing":
        (root / "apps/ewwayd/ewwayd").unlink()
    disk = work / "boot.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    guest_home(root, disk, install=True)

    def check(proc, directory, unused, timeout):
        limit = time.monotonic() + timeout
        while proc.poll() is None and time.monotonic() < limit:
            time.sleep(.1)
            data = (directory / "serial.log").read_text(errors="replace")
            ready = "WL_BOOT ready pid=" in data
            fallback = "WL_MISA_NEXT" in data
            if case != "ready" and fallback and not ready and "WL_BOOT fallback=misa" in data:
                if ("WL_BOOT timeout pid=" in data) != (case == "hung"):
                    raise RuntimeError("unexpected timeout state")
                print(f"PASS {case} executable reaches next shell command")
                return
            if case == "ready" and ready and "SHELL_READY" in data:
                time.sleep(1)
                if "WL_MISA_NEXT" not in (directory / "serial.log").read_text(errors="replace"):
                    print("PASS ready handshake holds foreground")
                    return
            if fallback or (ready and case != "ready"):
                break
        raise RuntimeError("Wayland supervision failed")

    boot_image(args, work, check, disk, snapshot=False)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--sdk", type=Path, default=PORT.parent / "system/build_aarch64/virt")
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--timeout", type=int, default=60)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    args.output = None
    for case in ("hung", "missing", "ready"):
        with tempfile.TemporaryDirectory() as tmp:
            test(args, Path(tmp), case)
