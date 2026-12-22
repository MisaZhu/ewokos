"""Boot the upstream probe in a private copy of a WAYLAND=yes virt X image."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("binary", type=Path)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[5])
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    port = args.repo.resolve() / "porting.qemu"
    sys.path.insert(0, str(port))
    import test_desktop as desktop
    from test_wayland import pattern

    def scenario(proc, work, terminal, timeout):
        if "QMP" not in json.loads(proc.stdout.readline()):
            raise RuntimeError("Missing QMP greeting")
        desktop.qmp(proc, "qmp_capabilities")
        deadline = time.monotonic() + timeout
        serial = work / "serial.log"
        screen = work / "upstream.ppm"
        expected = ("EWWAYD_READY", "UPSTREAM_REGISTRY_OK", "UPSTREAM_CONFIGURE_OK",
                    "UPSTREAM_FRAME_OK")
        while time.monotonic() < deadline and proc.poll() is None:
            log = serial.read_text(errors="replace")
            if "UPSTREAM_FAIL" in log or "EWWAYD_REJECT" in log:
                break
            if all(tag in log for tag in expected):
                desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
                if pattern(screen.read_bytes()):
                    desktop.qmp(proc, "screendump", filename=str(work / "upstream.png"), format="png")
                    print("PASS", *expected, "XWin quadrant pixels")
                    return
            time.sleep(0.25)
        print(serial.read_text(errors="replace")[-3500:])
        raise RuntimeError("Missing guest markers or client pixels")

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(port / "system/build_aarch64", work / "root")
        args.kernel = port / "kernel/kernel8.img"
        target = args.root / "bin/waytest"
        shutil.copy2(args.binary, target)
        target.chmod(0o755)
        init = args.root / "etc/init.rd"
        profile = init.read_text()
        session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
        if profile.count(session) != 1 or not (args.root / "apps/ewwayd/ewwayd").is_file():
            raise RuntimeError("Expected virt X profile with WAYLAND=yes")
        init.write_text(profile.replace(session, "") +
                        "\n@/bin/sleep 4\n@/bin/bgrun /apps/ewwayd/ewwayd\n" +
                        "@/bin/sleep 2\n@/bin/session -t /dev/tty0 /bin/waytest\n")
        desktop.run(args, work, scenario)


if __name__ == "__main__":
    main()
