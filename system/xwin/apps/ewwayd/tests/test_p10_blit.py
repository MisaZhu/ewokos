"""Run both trial modes in the unprivileged session of a disposable virt image."""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = Path(__file__).resolve().parent

# Guest stdout isn't attached to serial. Preserve the trial logic, redirect
# only its diagnostics and run both entry points as the real session user.
PROBE = r"""
#include <stdio.h>
#include <ewoksys/klog.h>
#include <unistd.h>
#define main trial
#define printf klog
#define puts(s) klog("%s\n",s)
#include "wlblit.c"
#undef main
int main(void) {
    char *cmd[]={"wlblit","cpu",NULL};
    int cpu=trial(2,cmd);
    cmd[1]="g2d";
    int gpu=trial(2,cmd);
    klog("WL_TRIAL uid=%d cpu=%d g2d=%d done\n",getuid(),cpu,gpu);
    return cpu;
}
"""


def check_report(work):
    """These fixtures test the report, never stand in for device results."""
    cpu, trial, before, after = [work / key for key in ("cpu", "g2d", "before", "after")]

    def rows(mode, base):
        return [f"WL_BLIT mode={mode} version=690 hz=0 sample={i} ns={base+i} "
                "fine=1 scratch=4194304 power_mw=NA equal=1\n" for i in range(32)]

    def run(ok):
        result = subprocess.run([sys.executable, HERE / "p10_blit.py", cpu, trial, before, after],
                                text=True, capture_output=True)
        if (result.returncode == 0) != ok:
            raise RuntimeError(result.stdout + result.stderr)
        if ok and json.loads(result.stdout)["difference"]["median_ns"] != -50:
            raise RuntimeError("Incorrect paired latency")

    cpu.write_text("".join(rows("cpu", 150)))
    sample = "".join(rows("g2d", 100))
    trial.write_text(sample)
    before.write_text("blit ok=5 reject=1 error=0 cpu=2")
    after.write_text("blit ok=37 reject=1 error=0 cpu=3")
    run(False)
    after.write_text("blit ok=37 reject=1 error=0 cpu=2")
    run(True)
    trial.write_text("".join(rows("g2d", 100)[:-1]))
    run(False)
    trial.write_text(sample.replace("equal=1", "equal=0", 1))
    run(False)
    print("PASS report fixtures including CPU replay, missing sample and pixel mismatch")


def scenario(proc, work, _term, timeout):
    from test_desktop import qmp
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        log = (work / "serial.log").read_text(errors="replace")
        if "WL_TRIAL uid=100 cpu=0 g2d=2 done" in log:
            rows = re.findall(r"WL_BLIT mode=cpu version=0 hz=0 sample=(\d+) ns=\d+ "
                              r"fine=[01] scratch=4194304 power_mw=NA equal=1", log)
            if rows != list(map(str, range(32))):
                raise RuntimeError("Unexpected CPU samples")
            if "WL_BLIT unavailable version=0 hz=0 fallback=cpu" not in log or "mode=g2d" in log:
                raise RuntimeError("Missing rejection on virt")
            print("PASS virt CPU 32/32 equal and no G2D submission")
            return
        if " done" in log.partition("WL_TRIAL uid=")[2] or proc.poll() is not None:
            break
        time.sleep(.1)
    raise RuntimeError("Missing successful trial marker")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--port", type=Path, required=True)
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--output", type=Path)
    args = parser.parse_args()
    sys.path.insert(0, str(args.port.resolve()))
    from test_wayland_native import boot
    with tempfile.TemporaryDirectory() as tmp:
        work = Path(tmp)
        check_report(work)
        args.root = shutil.copytree(args.port / "system/build_aarch64_wayland", work / "root")
        args.kernel = args.port / "kernel/kernel8.img"
        obj = work / "trial.o"
        subprocess.run(["aarch64-none-elf-gcc", "-I", HERE.parent, "-x", "c", "-std=c99",
                        "-D__ewokos__=1", "-fPIC", "-mno-outline-atomics", "-O2",
                        "-I", args.sdk / "include", "-c", "-", "-o", obj],
                       input=PROBE, text=True, check=True)
        subprocess.run(["aarch64-none-elf-ld", "-Ttext=100", obj, "-L", args.sdk / "lib",
                        "-lg2dclient", "--start-group", "-lewoksys", "-lc", "-lgloss",
                        "-lopenlibm", "--end-group", "-o", args.root / "apps/ewwayd/ewwayd"],
                       check=True)
        boot(args, work, scenario)


if __name__ == "__main__":
    main()
