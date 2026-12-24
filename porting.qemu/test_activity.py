"""Boot Activity Monitor on HiDPI Misa and exercise it via virtio input.

Build the AArch64 virt desktop with NSH=yes. Use --output DIR to keep
screenshots and the serial log. Use --quit-helper for a separate Force Quit
check confined to a temporary guest copy of sleep.
"""
import argparse
import json
from pathlib import Path
import shutil
import subprocess
import tempfile
import time

from test_desktop import H, PORT, W, button, controls, move, qmp
from test_nsh_gallery import machine, wait_for


def image(work, args):
    root = work / "rootfs"
    if not (args.rootfs / "apps/nsh/nsh").is_file():
        raise RuntimeError("Build the virt desktop with NSH=yes")
    app = args.rootfs / "apps/activity"
    if not (app / "activity").is_file():
        raise RuntimeError("Missing Activity Monitor launcher")
    for resource in (PORT.parent / "system/xwin/apps/activity/res").iterdir():
        if resource.suffix in (".ts", ".tsx", ".png"):
            if (app / "res" / resource.name).read_bytes() != resource.read_bytes():
                raise RuntimeError(f"Stale Activity Monitor resource {resource.name}")
    shutil.copytree(args.rootfs, root)
    init = root / "etc/init.rd"
    profile = init.read_text()
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    if profile.count(session) != 1 or "/bin/x/xsession misa" not in profile:
        raise RuntimeError("Expected the virt Misa startup profile")
    if args.quit_helper:
        init.write_text(profile.replace(session, ""))
        helper = root / "apps/testhelper"
        helper.mkdir()
        shutil.copy2(root / "bin/sleep", helper / "testhelper")
        with (root / "etc/x/xinit.rd").open("a") as xinit:
            xinit.write("\n@/apps/testhelper/testhelper 600 &\n@/bin/sleep 3\n"
                        "@/apps/activity/activity &\n")
        # Constrain the native call in the disposable guest to this one
        # process even if a future layout or input change selects another row.
        with (root / "apps/nsh/res/api.js").open("a") as api:
            api.write("""
;(() => {
    const quit = globalThis.nativeActivityQuit;
    globalThis.nativeActivityQuit = (pid, uuid) => {
        const snap = globalThis.nativeProcessSnapshot("cpu");
        const target = snap.processes.find(p => p.pid === pid && String(p.uuid) === uuid);
        if (!target || target.user !== "misa" || target.cmd.trim().split(" ")[0] !== "/apps/testhelper/testhelper")
            return false;
        return quit(pid, uuid);
    };
})();
""")
    else:
        init.write_text(profile.replace(session, "") + "\n@/bin/sleep 4\n"
                        "@/bin/session -t /dev/tty0 /apps/activity/activity\n")
    disk = work / "activity.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def exercise(proc, work, out, args):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + args.timeout
    if not args.quit_helper:
        wait_for(proc, out / "serial.log", "nsh: loaded /apps/activity/res/App.tsx", deadline)

    def frame(booting=False):
        path = work / "frame.ppm"
        qmp(proc, "screendump", filename=str(path), format="ppm")
        data = path.read_bytes().split(b"\n", 3)[3]
        if len(data) != W*H*3:
            # Before the framebuffer driver sets its mode, TCG may expose
            # the firmware console. Only tolerate it during window discovery.
            if booting:
                return None
            raise RuntimeError("Expected 2560x1440 guest display")
        return data

    def save(name):
        qmp(proc, "screendump", filename=str(out / (name + ".png")), format="png")

    move(proc, 2370, 1150)
    while time.monotonic() < deadline:
        data = frame(booting=True)
        title = controls(data) if data else None
        if title:
            # The middle Misa traffic light anchors the HiDPI client.
            left, top = title[0] - 49, title[1] + 19
            break
        time.sleep(.2)
    else:
        save("missing-window")
        raise RuntimeError("Activity Monitor did not appear")

    def area(data, x, y, width, height):
        start = 3 * (left + 2*x + W*(top + 2*y))
        return b"".join(data[i:i+6*width]
                        for i in range(start, start + 6*height*W, 3*W))

    def tap(x, y):
        move(proc, left + 2*x, top + 2*y)
        button(proc, True)
        button(proc, False)
        move(proc, 2370, 1150)

    def expect(name, check):
        end = time.monotonic() + 8
        while time.monotonic() < end:
            data = frame()
            if check(data):
                save(name)
                print(name, flush=True)
                return data
            time.sleep(.2)
        save("failure-" + name)
        raise RuntimeError(f"Unexpected Activity Monitor display at {name}")

    def table(data):
        return area(data, 12, 82, 955, 390)

    def heading(data):
        return area(data, 12, 55, 955, 24)

    def selected(data):
        return area(data, 14, 82, 950, 390).count(bytes.fromhex("0979ee")) > 15000

    if args.quit_helper:
        save("misa")
        tap(867, 27)
        for key in "testhelperz":
            qmp(proc, "send-key", keys=[{"type": "qcode", "data": key}], **{"hold-time": 40})
            time.sleep(.25)
        time.sleep(.7)
        empty = table(frame())
        save("no-match")
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": "backspace"}])
        expect("testhelper", lambda data: table(data) != empty)
        tap(95, 92)
        expect("selected", selected)
        tap(276, 27)
        save("helper-info")
        tap(75, 150)
        tap(241, 27)
        expect("confirm", lambda data: area(data, 570, 315, 120, 85)
               .count(bytes.fromhex("e7333d")) > 2000)
        tap(630, 352)
        expect("gone", lambda data: table(data) == empty)
        time.sleep(2)
        expect("still-gone", lambda data: table(data) == empty)
        print("ACTIVITY_QUIT_OK")
        return

    # Each page must move the active segment and draw a distinct header.
    headers = set()
    tabs = ["cpu", "memory", "energy", "disk", "network", "cpu-return"]
    for idx, name in enumerate(tabs):
        center = 416 + 80 * (idx % 5)
        if idx:
            tap(center, 27)

        def active(data):
            whites = [area(data, x-26, 16, 52, 22).count(b"\xff"*3)
                      for x in range(416, 737, 80)]
            return (whites[idx % 5] > 2000 and min(whites) < 1000
                    and (heading(data) not in headers or name == "cpu-return"))

        current = expect(name, active)
        headers.add(heading(current))

    before = table(current)
    expect("live", lambda data: table(data) != before)
    tap(332, 27)
    tap(332, 74)
    # The last live update may still be painting when the click is
    # delivered. Wait for the Paused subtitle before freezing the baseline.
    expect("pause", lambda data: area(data, 17, 26, 100, 20).count(bytes.fromhex("f43840")) > 5)
    time.sleep(.6)
    paused = table(frame())
    time.sleep(2.5)
    expect("paused", lambda data: table(data) == paused)

    tap(80, 66)
    time.sleep(.6)
    sorted_rows = table(expect("sorted", lambda data: table(data) != paused))
    move(proc, left + 300, top + 750)
    button(proc, True)
    try:
        for y in range(700, 480, -50):
            move(proc, left + 300, top + y)
    finally:
        button(proc, False)
    move(proc, 2370, 1150)
    time.sleep(.6)
    scrolled = table(expect("drag", lambda data: table(data) != sorted_rows and not selected(data)))

    tap(867, 27)
    time.sleep(.4)
    for key in [*"xserverz", "backspace", "d"]:
        qmp(proc, "send-key", keys=[{"type": "qcode", "data": key}], **{"hold-time": 40})
        time.sleep(.2)
        if key == "z":
            time.sleep(.7)
            empty = table(expect("empty", lambda data: table(data) != scrolled))
    time.sleep(.7)
    expect("search", lambda data: table(data) != empty and table(data) != sorted_rows)
    tap(95, 92)
    row = expect("selection", selected)
    tap(276, 27)
    expect("info", lambda data: area(data, 365, 200, 270, 200)
           != area(row, 365, 200, 270, 200))
    tap(90, 150)
    expect("dismiss", lambda data: table(data) == table(row))
    print("ACTIVITY_OK")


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
    parser.add_argument("--timeout", type=int, default=100)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--quit-helper", action="store_true")
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
