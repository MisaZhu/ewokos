"""QEMU window management checks on a private native image with two logical outputs."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parents[5] / "porting.qemu"
sys.path.insert(0, str(PORT))
from test_desktop import W, H, button, click, move, pixel, qmp, run


def scenario(proc, work, terminal, timeout):
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic()+timeout
    serial = work / "serial.log"
    shot = work / "frame.ppm"

    def key(*codes):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=c) for c in codes],
            **{"hold-time": 100})
        time.sleep(.32)

    def drag(x, y, end_x, end_y):
        move(proc, x, y)
        button(proc, True)
        move(proc, end_x, end_y)
        button(proc, False)
        move(proc, 2100, 910)

    def wait(name, check, marker="SHELL_READY"):
        end = min(deadline, time.monotonic()+(70 if name == "desktop" else 20))
        while time.monotonic() < end:
            time.sleep(.25)
            log = serial.read_text(errors="replace")
            if any(e in log for e in ("EWWAYD_REJECT", "EWWAYD_CLIENT_FAIL", "WL_NATIVE_FAILED",
                                       "SHELL_EXEC_FAIL", "SHELL_FORK_FAIL")):
                break
            if marker not in log:
                continue
            qmp(proc, "screendump", filename=str(shot), format="ppm")
            _, dims, _, data = shot.read_bytes().split(b"\n", 3)
            if dims != f"{W} {H}".encode():
                raise RuntimeError("Expected the default QEMU resolution")

            if check(lambda x, y: pixel(data, x, y).hex()):
                print(name, flush=True)
                return data
        qmp(proc, "screendump", filename=str(work / "failure.png"), format="png")
        raise RuntimeError(f"{name} failed\n{serial.read_text(errors='replace')[-1800:]}")

    title, paper, bar = "243552", "fffefa", "152539"
    nx, ny, half = W//2-398, H//2-212, W//2

    def normal(x, y):
        return lambda px: (px(x+250, y-8) == title and px(x+540, y+390) == paper
                           and px(x+565, y+390) != paper and px(x+540, y+405) != paper)

    wait("desktop", lambda px: px(600, 2) == bar)
    key("f2")
    original = wait("notes", normal(nx, ny), "APP_READY notes")
    move(proc, nx+220, ny-10)
    for down in (True, False, True, False):
        qmp(proc, "input-send-event", events=[
            dict(type="btn", data=dict(button="left", down=down))])
        time.sleep(.065)
    move(proc, 2100, 910)
    maximum = lambda px: (px(200, 57) == title and px(half-4, H-100) == paper and
                          px(half-4, H-94) != paper and px(half+5, H-100) != paper)
    wait("double click maximizes inside output work area", maximum)
    key("f11")
    wait("fullscreen", lambda px: px(half-5, H-5) == paper and px(700, 5) == "fff1cb"
         and px(half+40, 5) == bar)
    click(proc, (16, 16))
    wait("fullscreen restores maximized state", maximum)
    click(proc, (half-36, 56))
    wait("restored exact original geometry", normal(nx, ny))
    click(proc, (nx+500, ny-12))
    wait("minimized", lambda px: px(nx+250, ny-8) != title and px(nx+100, ny+100) != paper)
    key("a")
    click(proc, (300, 20))
    wait("overview", lambda px: px(5, 5) == "122138" and px(half+150, H//2) == paper)
    click(proc, (half, H//2))
    restored = wait("restored by thumbnail", normal(nx, ny))
    def text_row(image):
        return b"".join(image[((ny+y)*W+nx+10)*3:((ny+y)*W+nx+190)*3] for y in range(65, 105))
    if text_row(original) != text_row(restored):
        raise RuntimeError("Minimized Notes received keyboard input")
    key("alt", "2")
    wait("empty workspace", lambda px: px(nx+250, ny-8) != title)
    click(proc, (400, 20))
    wait("restored workspace", normal(nx, ny))
    drag(nx+220, ny-10, 1790, 370)
    wait("cross output", normal(1570, 380))
    # Use samples well inside the content, tolerating QMP absolute-axis rounding.
    drag(1790, 370, W-3, 380)
    wait("right tile on second output", lambda px: px(W-5, H-100) == paper and
         px(W-500, 57) == title and px(W-650, 400) != paper)
    key("alt", "left")
    wait("left tile on second output", lambda px: px(half+10, H-100) == paper and
         px(half+250, 57) == title and px(W-5, 400) != paper)
    click(proc, (half+half//2-36, 56))
    wait("tile restores moved geometry", normal(1570, 380))
    click(proc, (2118, 368))
    wait("closed", lambda px: px(1820, 372) != title, "WL_CLOSE 1")
    key("f2")
    wait("remembered application and workspace position", normal(1570, 380))
    key("alt", "shift", "2")
    wait("move window to second workspace", lambda px: normal(1570, 380)(px)
         and px(431, 16) == "246bd3")
    key("alt", "1")
    wait("original workspace clear", lambda px: px(1820, 372) != title)
    key("alt", "2")
    wait("second workspace focus restored", normal(1570, 380))
    print("PASS P6 window geometry, focus, workspace, overview and outputs")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=200)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(args.root, work / "root")
        path = args.root / "etc/display.json"
        path.write_text(json.dumps({**json.loads(path.read_text()), "wayland_split": 2}))
        run(args, work, scenario)
