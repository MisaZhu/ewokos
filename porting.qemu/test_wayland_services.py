"""Exercise the worker process, virtual sound driver and missing devices on TCG."""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent


def build(sdk, work):
    source = PORT.parent / "system/xwin/apps/ewwayd"
    objects = []
    for unit in ("services.c", "tests/services_guest.c"):
        obj = work / (Path(unit).stem + ".o")
        subprocess.run(["aarch64-none-elf-gcc", "-march=armv8-a", "-mno-outline-atomics",
                        "-O2", "-DSERVICE_WATCHDOG_TEST", "-std=c99", "-D__ewokos__=1", "-Wall", "-Wextra",
                        "-Werror", "-Wno-unused-parameter", "-I", sdk / "include",
                        "-c", source / unit, "-o", obj], check=True)
        objects.append(obj)
    output = work / "probe"
    subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", "--wrap=dev_cntl", *objects, "-o", output,
                    "-L", sdk / "lib", "-lbsp", "-larch_virt", "--start-group",
                    "-lewoksys", "-lc", "-lgloss", "-lopenlibm", "--end-group"], check=True)
    return output


def run(args, work, absent):
    root = shutil.copytree(args.root, work / "root")
    target = root / "apps/ewwayd/ewwayd"
    shutil.copy2(args.probe, target)
    shutil.copy2(args.probe, root / "bin/wlsession")
    if args.snd:
        shutil.copy2(args.snd, root / "drivers/virt/snd")
    profile = root / "etc/init.rd"
    data = profile.read_text()
    # Both probes require a missing network service, even on a P9 rootfs.
    data = "".join(line for line in data.splitlines(keepends=True)
                   if "/drivers/netd " not in line and "/drivers/virt/net " not in line)
    marker = "@/bin/bgrun /bin/wlsession"
    if marker not in data:
        raise RuntimeError("Expected standalone Wayland profile")
    if absent:
        data = "".join(line for line in data.splitlines(keepends=True) if "/drivers/timed " not in line)
        data = data.replace(marker, marker + " absent")
    elif "/dev/time" not in data:
        data = data.replace(marker, "@/bin/ipcserv /drivers/timed /dev/time\n" + marker)
    if "/dev/sound0" not in data:
        data = data.replace(marker, "@/bin/bgrun /drivers/virt/snd /dev/sound0\n" + marker)
    profile.write_text(data)
    image = work / "services.img"
    log = work / ("absent.log" if absent else "serial.log")
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, image, "512M"], check=True)
    cmd = ["qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
           "-cpu", "max", "-m", "1024", "-smp", "4", "-display", "none",
           "-serial", f"file:{log}", "-device", "ramfb", "-kernel", args.kernel,
           "-drive", f"file={image},format=raw,id=blk0,if=none",
           "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
           "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device"]
    keys = ("SERVICES_ABSENT_OK", "WL_SERVICES_READY time=0 battery=0 network=0 volume=0 brightness=0")
    if absent and args.watchdog:
        keys += ("SERVICES_STALLED", "SERVICES_REAPED")
    if not absent:
        keys = ("SERVICES_OK", "SERVICES_DENIED_FOREIGN_UID", "SERVICES_DENIED_NONOWNER_PCM")
        cmd += ["-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd"]
    with subprocess.Popen(cmd) as proc:
        try:
            deadline = time.monotonic()+args.timeout
            while proc.poll() is None and time.monotonic() < deadline:
                time.sleep(.2)
                text = log.read_text(errors="replace") if log.exists() else ""
                if all(key in text for key in keys):
                    print("PASS missing clock and sound hardware" if absent else
                          "PASS clock, mixer, PCM continuity, access checks, notifications and worker exit")
                    return
                if "SERVICES_FAIL" in text:
                    break
            raise RuntimeError(log.read_text(errors="replace")[-1500:])
        finally:
            proc.terminate()
            proc.wait(timeout=5)
            if args.output:
                args.output.mkdir(parents=True, exist_ok=True)
                shutil.copy2(log, args.output)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--probe", type=Path)
    parser.add_argument("--sdk", type=Path, default=PORT.parent / "system/build_aarch64/virt")
    parser.add_argument("--snd", type=Path)
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=45)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        args.watchdog = not args.probe
        if not args.probe:
            args.probe = build(args.sdk, Path(tmp))
        for absent in (False, True):
            with tempfile.TemporaryDirectory(dir=tmp) as work:
                run(args, Path(work), absent)
