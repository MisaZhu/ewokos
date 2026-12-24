"""Check System Settings through the HiDPI virt desktop and actual mouse input.

Pass --fixture for sample hardware in the disposable guest only. Without it the
installed Settings interface is tested against the normal virt drivers.
"""
import argparse
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, button, move, qmp
from test_nsh_gallery import machine, wait_for


def image(work, args):
    root = work / "rootfs"
    app = root / "apps/settings"
    for file in ("settings", "res/icon.png"):
        if not (args.rootfs / "apps/settings" / file).is_file():
            raise RuntimeError(f"Missing /apps/settings/{file}, build the virt X desktop")
    shutil.copytree(args.rootfs, root)
    # Remove the optional scripting runtime from the test image to ensure
    # Settings can launch on a native-only desktop.
    runtime = root / "apps/nsh"
    if runtime.is_dir():
        shutil.rmtree(runtime)
    if args.fixture:
        # Compile in a temporary source copy. Neither its objects nor its
        # binary can be reused by a subsequent production build.
        system = PORT.parent / "system"
        src = system / "xwin/apps/settings"
        temp = work / "settings"
        shutil.copytree(src, temp, ignore=shutil.ignore_patterns("aarch64"))
        subprocess.run(["make", "-C", temp, "ARCH=aarch64", "HW=virt",
                        f"SYS_DIR={system}", f"APP_DIR={app}",
                        "BSP_LFLAGS=-lbsp -larch_virt",
                        "SETTINGS_FLAGS=-DEWOK_SETTINGS_FIXTURE"], check=True)
    init = root / "etc/init.rd"
    profile = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt Misa startup profile")
    init.write_text(profile.replace(session, "") + "\n@/bin/sleep 4\n"
                    "@/bin/session -t /dev/tty0 /apps/settings/settings\n")
    disk = work / "settings.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def exercise(proc, work, out, args):
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + args.timeout
    wait_for(proc, out / "serial.log", "SETTINGS_READY", deadline)

    def frame(booting=False):
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != W*H*3:
            if booting:
                return None
            raise RuntimeError("Expected 2560x1440 guest display")
        return data

    def save(name):
        qmp(proc, "screendump", filename=str(out / (name + ".png")), format="png")

    # Locate Wi-Fi via the selected sidebar fill, independent of desktop insets.
    move(proc, 2370, 1150)
    blue = bytes.fromhex("0576ed")
    while time.monotonic() < deadline:
        data = frame(booting=True)
        if data is None:
            time.sleep(.2)
            continue
        runs = []
        for y in range(0, H, 3):
            row = data[y*W*3:(y+1)*W*3]
            if row.count(blue) > 280:
                runs.append((y, row.find(blue*15)//3))
        if len(runs) >= 18:
            x = min(r[1] for r in runs) + 200
            wifi = (runs[0][0]+runs[-1][0])//2
            break
        time.sleep(.3)
    else:
        save("missing-sidebar")
        raise RuntimeError("Settings sidebar did not appear")

    def panel(data):
        return b"".join(data[(r*W+x+300)*3:(r*W+x+1330)*3]
                        for r in range(wifi-205, wifi+620, 2))

    def check(name, y, previous=None):
        while time.monotonic() < deadline:
            data = frame()
            row = data[(y*W+x-195)*3:(y*W+x+205)*3]
            body = panel(data)
            if row.count(blue)>200 and body!=previous and body.count(bytes.fromhex("f6f6f7"))>12000:
                save(name)
                print(name, "selected", flush=True)
                return body
            time.sleep(.3)
        save("missing-"+name)
        raise RuntimeError(f"Missing selection or unchanged content for {name}")

    def region(data, left, top, width, height):
        start = 3*((wifi+top)*W + x+left)
        return b"".join(data[i:i+3*width]
                        for i in range(start, start+3*height*W, 3*W))

    def expect(name, predicate):
        until = min(deadline, time.monotonic()+8)
        while time.monotonic() < until:
            data = frame()
            if predicate(data):
                save(name)
                print(name, flush=True)
                return panel(data)
            time.sleep(.2)
        save("missing-"+name)
        raise RuntimeError(f"Unexpected display for {name}")

    def tap(dx, dy):
        move(proc, x+dx, wifi+dy)
        button(proc, True)
        button(proc, False)
        # Park inside a neutral area so a hover state never changes
        # the panel image while checking a drag, toggle or placeholder.
        move(proc, x+1060, wifi-278)

    def selected(data, dy):
        return region(data, -195, dy, 400, 1).count(blue) > 200

    body = check("wifi", wifi)
    if args.fixture:
        original_panel = body
        # Exercise real DOWN/DRAG/UP delivery over a pressable row. The green
        # connection indicator must move with the content, not just change
        # color like a hover state. Keep it in view throughout the drag.
        def swipe(start, dy):
            move(proc, x+580, wifi+start)
            button(proc, True)
            try:
                for i in range(1, 5):
                    move(proc, x+580, wifi+start+dy*i//4)
            finally:
                button(proc, False)
            move(proc, x+1060, wifi-278)

        def indicator(data):
            for y in range(wifi-200, wifi+20):
                if bytes.fromhex("34c759")*8 in data[(y*W+x+300)*3:(y*W+x+375)*3]:
                    return y
            return None

        original = indicator(frame())
        if original is None:
            raise RuntimeError("No connected Wi-Fi indicator before drag")
        swipe(435, -120)
        while time.monotonic() < deadline:
            scrolled = frame()
            moved = indicator(scrolled)
            if moved is not None and 48 <= original-moved <= 130:
                break
            time.sleep(.2)
        else:
            save("missing-scroll")
            raise RuntimeError("Dragging a network did not scroll Wi-Fi")
        save("wifi-scrolled")
        # An unintended tap would insert the Remember button to the right
        # of the second row. Check that area before the reverse gesture
        # can hide any accidental expansion.
        def second_row(data, offset):
            return b"".join(data[(r*W+x+1125)*3:(r*W+x+1295)*3]
                            for r in range(wifi+502-offset, wifi+532-offset))

        if second_row(scrolled, original-moved).count(bytes.fromhex("e7e7e9")) > 2000:
            raise RuntimeError("Drag changed network row contents")
        swipe(315, 200)
        while time.monotonic() < deadline:
            # The exact previous panel must return, with no expanded row
            # and no Remember action from either gesture.
            if panel(frame()) == body:
                break
            time.sleep(.2)
        else:
            save("unexpected-drag-result")
            raise RuntimeError("Reverse drag failed or activated a network")
        save("wifi-restored")
        print("Wi-Fi scrolled", original-moved, "pixels and returned", flush=True)

        # Expand first access point under Other Networks. A new 41pt row appears.
        tap(580, 435)
        before = body.count(bytes.fromhex("e7e7e9"))
        body = check("wifi-details", wifi, body)
        # The newly revealed Remember button has a 97x26 logical fill.
        if body.count(bytes.fromhex("e7e7e9")) < before + 2000:
            raise RuntimeError("No Remember action after expanding the first access point")
        tap(1220, 517)
        body = expect("remembered", lambda d: panel(d) != body and
                      region(d, 1170, 495, 94, 40).count(bytes.fromhex("e7e7e9")) < 100)
        tap(570, 235)
        expect("remembered-details", lambda d:
               region(d, 1170, 299, 94, 36).count(bytes.fromhex("e7e7e9")) > 1700)
        tap(1220, 317)
        body = expect("removed", lambda d: panel(d) == original_panel)

    for name, offset in (("bluetooth", 34), ("network", 68), ("battery", 136),
                         ("general", 182), ("wifi-return", 0)):
        y = wifi+2*offset
        tap(0, 2*offset)
        body = check(name, y, body)
        if name == "network":
            tap(0, 204)  # VPN is an intentionally inactive placeholder.
            expect("vpn-disabled", lambda d: selected(d, 136) and panel(d) == body)
        if name == "battery":
            for label, color in [("off", "c5c5ca"), ("on", "007aff")]:
                tap(1274, 338)
                expect("refresh-"+label, lambda d:
                       region(d, 1230, 317, 90, 44).count(bytes.fromhex(color)) > 1400)

    tap(319, -278)
    body = check("back-general", wifi+364, body)
    tap(391, -278)
    body = check("forward-wifi", wifi, body)
    tap(0, -278)
    for key in "batt":
        qmp(proc, "send-key", keys=[{"type":"qcode","data":key}], **{"hold-time":40})
        time.sleep(.25)
    expect("filtered", lambda d: not selected(d, 0) and
           region(d, -180, -100, 350, 550).count(bytes.fromhex("ededf0")) > 190000)
    tap(0, -186)
    body = check("filtered-battery", wifi-186, body)
    tap(194, -278)
    expect("search-clear", lambda d: selected(d, 272) and not selected(d, -186))
    print("SETTINGS_OK", flush=True)


def run(args, work):
    out = (args.output or work).resolve()
    out.mkdir(parents=True, exist_ok=True)
    log = out / "serial.log"
    log.write_text("")
    cmd = machine(image(work, args), log, args)
    if args.hvf:
        cmd[2] = cmd[2].replace("tcg", "hvf")
        cmd[4] = "host"
    with subprocess.Popen(cmd, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            exercise(proc, work, out, args)
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--rootfs", type=Path, default=PORT / "system/build_aarch64")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=125)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--fixture", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
