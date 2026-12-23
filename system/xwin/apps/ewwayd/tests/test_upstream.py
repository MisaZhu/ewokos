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
    parser.add_argument("--native", action="store_true", help="Boot wlsession and test popup lifecycle")
    parser.add_argument("--popup", action="store_true", help="Also test popup lifecycle in XWin")
    parser.add_argument("--split", action="store_true", help="Require two logical outputs on native virt")
    parser.add_argument("--grab", action="store_true", help="Test ordered clipboard FDs and popup grab dismissal")
    parser.add_argument("--compositor", type=Path, help="Override the compositor in the temporary native image")
    args = parser.parse_args()
    if (args.grab or args.compositor) and not args.native:
        parser.error("--grab and --compositor require --native")
    if args.split and not args.native:
        parser.error("--split requires --native")
    popup = args.native or args.popup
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
        if args.native:
            expected += ("WL_NATIVE", "xdev=absent", "UPSTREAM_SOURCE_DROP_OK",
                         "UPSTREAM_SELECTION_OK transfers=%d cancelled=2" % (4 if args.grab else 2))
        if args.grab:
            expected += ("UPSTREAM_ORDERED_PASTE_OK",)
        if args.split:
            expected += ("UPSTREAM_OUTPUT 0 x=0 y=0 w=1280 h=1440 entered=1",
                         "UPSTREAM_OUTPUT 1 x=1280 y=0 w=1280 h=1440 entered=1")
        sent_key = seen_popup = pressed = False
        while time.monotonic() < deadline and proc.poll() is None:
            log = serial.read_text(errors="replace")
            if "UPSTREAM_FAIL" in log or "EWWAYD_REJECT" in log:
                break
            if args.native and not sent_key and "UPSTREAM_KEY_READY" in log:
                desktop.qmp(proc, "send-key", keys=[{"type": "qcode", "data": "a"}])
                sent_key = True
            if all(tag in log for tag in expected):
                desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
                ppm = screen.read_bytes()
                if popup:
                    # Require an exact popup location relative to the real top left
                    # of the parent, then verify the same pixels have been restored.
                    rgb = ppm.split(b"\n", 3)[3]
                    width = int(ppm.split(b"\n", 2)[1].split()[0])
                    cyan, orange = bytes.fromhex("18bad0"), bytes.fromhex("fd8050")
                    pos = rgb.find(cyan*160 + orange*160)
                    if pos<0 or pos%3:
                        time.sleep(0.1)
                        continue
                    py, px = divmod(pos//3, width)
                    if args.grab and not pressed and "UPSTREAM_BUTTON_READY" in log:
                        desktop.move(proc, px+200, py+125)
                        desktop.button(proc, True)
                        pressed = True
                    def patch(color):
                        for row in (32, 54, 79):
                            start = pos + (row*width + 32)*3
                            if rgb[start:start+96*3] != color*96:
                                return False
                        return True
                    if not seen_popup and "UPSTREAM_POPUP_OK" in log and patch(bytes.fromhex("d72386")):
                        desktop.qmp(proc, "screendump", filename=str(work / "popup.png"), format="png")
                        seen_popup = True
                        if args.grab:
                            desktop.button(proc, False)
                            desktop.click(proc,(px+308,py-12))
                    if not seen_popup or "UPSTREAM_POPUP_DESTROY_OK" not in log or not patch(cyan):
                        time.sleep(0.15)
                        continue
                if pattern(ppm):
                    desktop.qmp(proc, "screendump", filename=str(work / "upstream.png"), format="png")
                    if args.grab:
                        if "UPSTREAM_DISMISS_OK" not in log:
                            break
                        desktop.click(proc,(px+308,py-12))
                        while time.monotonic()<deadline:
                            log = serial.read_text(errors="replace")
                            if "UPSTREAM_GRAB_OK" in log:
                                print("PASS grabbed dismissal then close")
                                return
                            time.sleep(.2)
                        break
                    print("PASS", *expected, "popup + restore" if popup else "quadrant pixels")
                    return
            time.sleep(0.25)
        print(serial.read_text(errors="replace")[-3500:])
        raise RuntimeError("Missing guest markers or client pixels")

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        image = "build_aarch64_wayland" if args.native else "build_aarch64"
        args.root = shutil.copytree(port / "system" / image, work / "root")
        args.kernel = port / "kernel/kernel8.img"
        target = args.root / "bin/waytest"
        shutil.copy2(args.binary, target)
        target.chmod(0o755)
        init = args.root / "etc/init.rd"
        profile = init.read_text()
        session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
        if not (args.root / "apps/ewwayd/ewwayd").is_file():
            raise RuntimeError("Expected a WAYLAND=yes image")
        if args.native:
            if "/bin/wlsession" not in profile or "/drivers/xserverd" in profile:
                raise RuntimeError("Expected native Wayland profile")
            if args.split:
                config = args.root / "etc/display.json"
                display = json.loads(config.read_text())
                display["wayland_split"] = 2
                config.write_text(json.dumps(display))
            original = args.root / "apps/ewwayd/ewwayd"
            real = original.with_name("ewwayd-real")
            original.rename(real)
            if args.grab:
                (args.root / "bin/waytest-grab").write_text("test\n")
            if args.compositor:
                shutil.copy2(args.compositor,real)
            shutil.copy2(target, original)
        else:
            if profile.count(session) != 1:
                raise RuntimeError("Expected virt X profile")
            profile = profile.replace(session, "") + (
                "\n@/bin/sleep 4\n@/bin/bgrun /apps/ewwayd/ewwayd\n@/bin/sleep 2\n")
            command = '"/bin/waytest popup"' if popup else "/bin/waytest"
            init.write_text(profile + "@/bin/session -t /dev/tty0 " + command + "\n")
        desktop.run(args, work, scenario)


if __name__ == "__main__":
    main()
