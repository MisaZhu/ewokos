"""Run the opt-in legacy desktop against a pre-P1 QEMU image without editing it."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--repo", type=Path, required=True, help="pre-P1 checkout with built virt X image")
    p.add_argument("--binary", type=Path, required=True)
    p.add_argument("--output", type=Path)
    p.add_argument("--timeout", type=int, default=95)
    p.add_argument("--hvf", action="store_true")
    args = p.parse_args()
    port = args.repo.resolve() / "porting.qemu"
    sys.path.insert(0, str(port))
    import test_desktop as desktop

    def scenario(proc, work, terminal, timeout):
        if "QMP" not in json.loads(proc.stdout.readline()):
            raise RuntimeError("Missing QMP greeting")
        desktop.qmp(proc, "qmp_capabilities")
        deadline = time.monotonic() + timeout
        serial = work / "serial.log"

        def capture(name):
            desktop.qmp(proc, "screendump", filename=str(work / (name + ".png")), format="png")

        def wait(marker):
            while time.monotonic() < deadline and proc.poll() is None:
                log = serial.read_text(errors="replace")
                if any(tag in log for tag in ("EWWAYD_REJECT", "EWWAYD_CLIENT_FAIL", "SHELL_EXEC_FAIL")):
                    break
                if marker in log:
                    return
                time.sleep(.25)
            capture("failure")
            print(serial.read_text(errors="replace")[-1750:])
            raise RuntimeError("Missing " + marker)

        wait("EWWAYD_LEGACY AF_UNIX+SysV")
        wait("EWWAYD_READY")
        time.sleep(1)
        capture("legacy")
        screen = work / "screen.ppm"
        desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
        _, dims, _, pixels = screen.read_bytes().split(b"\n", 3)
        w, h = map(int, dims.split())
        pos = pixels.find(bytes.fromhex("152539")*1200)
        if pos < 0 or pos%3:
            raise RuntimeError("Nested shell header missing")
        y, x = divmod(pos//3, w)
        print("host corner", x, y, "display", w, h, flush=True)
        for app, dx in (("notes",605), ("calc",675)):
            desktop.click(proc, (x+dx, y+750))
            wait("APP_READY " + app)
            time.sleep(.5)
            capture(app)
            desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
            raw = screen.read_bytes()
            if app == "notes":
                grey = bytes.fromhex("8793a0")
                desktop.qmp(proc, "send-key", keys=[{"type":"qcode","data":"a"}])
                for _ in range(16):
                    time.sleep(0.25)
                    desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
                    if screen.read_bytes().count(grey) < raw.count(grey):
                        break
                else:
                    capture("typing-failure")
                    raise RuntimeError("The first key did not replace the Notes placeholder")
                capture("typed")
            elif raw.count(bytes.fromhex("182840")) < 2000:
                raise RuntimeError("Calculator background missing")
        print("PASS nested legacy Notes and Calculator")

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(port / "system/build_aarch64", work / "rootfs")
        args.kernel = port / "kernel/kernel8.img"
        target = args.root / "home/misa/wlp3e890/ewwayd"
        target.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(args.binary, target)
        target.chmod(0o755)
        init = args.root / "etc/init.rd"
        profile = init.read_text()
        if "/drivers/xserverd" not in profile:
            raise RuntimeError("Expected X startup profile")
        init.write_text(profile+"\n@/bin/sleep 5\n@/bin/bgrun /home/misa/wlp3e890/ewwayd gk\n")
        desktop.run(args, work, scenario)


if __name__ == "__main__":
    main()
