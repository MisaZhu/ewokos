"""Run the libewwl swatch picker on an isolated copy of a P3 QEMU image."""
import argparse
import json
from pathlib import Path
import shutil
import sys
import tempfile
import time


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--repo", type=Path, default=Path(__file__).resolve().parents[4])
    parser.add_argument("--output", type=Path)
    parser.add_argument("--timeout", type=int, default=110)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    port = args.repo.resolve() / "porting.qemu"
    sys.path.insert(0, str(port))
    import test_desktop as desktop

    def scenario(proc, work, terminal, timeout):
        if "QMP" not in json.loads(proc.stdout.readline()):
            raise RuntimeError("Missing QMP greeting")
        desktop.qmp(proc, "qmp_capabilities")
        deadline = time.monotonic() + timeout
        serial = work / "serial.log"
        screen = work / "frame.ppm"
        x, y = desktop.W//2-298, desktop.H//2-142

        def wait(name, condition):
            while time.monotonic() < deadline and proc.poll() is None:
                time.sleep(.25)
                log = serial.read_text(errors="replace")
                if any(tag in log for tag in ("EWWAYD_REJECT", "EWWL_PALETTE_FAIL", "panic")):
                    break
                if "EWWL_PALETTE_OK" not in log:
                    continue
                desktop.qmp(proc, "screendump", filename=str(screen), format="ppm")
                rgb = screen.read_bytes().split(b"\n", 3)[3]
                if condition(lambda u,v: desktop.pixel(rgb,x+u,y+v).hex()):
                    print("PASS", name, flush=True)
                    return
            print(serial.read_text(errors="replace")[-900:])
            raise RuntimeError(name)

        wait("frame reuse + clipboard + reopen", lambda p: p(30,20)=="e24555" and p(10,236)=="e24555")
        desktop.qmp(proc, "send-key", keys=[{"type":"qcode","data":"3"}])
        wait("keyboard text", lambda p: p(10,236)=="f8c44f")
        desktop.click(proc,(x+90,y+20))
        wait("pointer", lambda p: p(10,236)=="ed8538")
        desktop.move(proc,x+352,y+252)
        desktop.button(proc,True)
        desktop.move(proc,x+412,y+302)
        desktop.button(proc,False)
        wait("resize", lambda p: p(10,287)=="ed8538" and p(400,20)=="9362db")
        desktop.click(proc,(x+408,y-12))
        wait("close", lambda p: p(30,20)!="e24555" and p(10,287)!="ed8538"
             and "EWWL_REOPEN_EXIT 0" in serial.read_text(errors="replace"))

    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        args.root = shutil.copytree(port / "system/build_aarch64_wayland", work / "root")
        args.kernel = port / "kernel/kernel8.img"
        target = args.root / "apps/ewwayd/ewwayd"
        target.rename(target.with_name("ewwayd-real"))
        directory = Path(__file__).resolve().parent / "aarch64"
        shutil.copy2(directory / "qemu_start",target)
        shutil.copy2(directory / "palette",args.root / "bin/palette")
        desktop.run(args,work,scenario)


if __name__=="__main__":
    main()
