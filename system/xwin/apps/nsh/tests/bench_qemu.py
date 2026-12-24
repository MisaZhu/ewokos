"""Run the three NSH benchmark modes in an isolated virt image, with no network.

Build the normal NSH=yes image, then make -f tests/bench.mk ARCH=aarch64
HW=virt bench in system/xwin/apps/nsh. Pass --output DIR and optionally --hvf.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time

NSH = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(NSH.parents[3] / "porting.qemu"))
from test_nsh_gallery import image, machine, qmp


def validate(text, app, order, repeats):
    modes = ["batch"] if order == "batch-only" else ["legacy", "full", "batch"]
    if order == "reverse":
        modes.reverse()
    records = {}
    for line in text.splitlines():
        if not line.startswith("BENCH_"):
            continue
        print(line, flush=True)
        tag, *fields = line.split()
        data = dict(field.split("=", 1) for field in fields)
        if tag == "BENCH_OK":
            if data["app"] != app or int(data["n"]) != repeats:
                raise ValueError(line)
            if len(set(data["pixels"].split(","))) != 2 or int(data["elapsed_us"]) <= 0:
                raise ValueError(line)
            records[data["mode"]] = data
    if list(records) != modes or f"BENCH_DONE app={app} result=0" not in text:
        raise RuntimeError(f"{app} incomplete benchmark")
    # Unlike xprocs, the switch has the same input data across child processes.
    if app == "switch" and len({r["pixels"] for r in records.values()}) != 1:
        raise RuntimeError("Mismatched rendered switch states")


def run(app, args):
    log = args.output / f"{app}-{args.order}.log"
    log.write_text("")

    def inject(res):
        # test_nsh_gallery.image() first makes a private copy. The path here
        # belongs to that copy, never to the source root or deployed system.
        shutil.copy2(args.binary, res.parent / "nsh")
        if app == "xprocs":
            entry = res.parents[1] / "xprocs/res/App.tsx"
            if entry.read_bytes() != (NSH.parent / "xprocs/res/App.tsx").read_bytes():
                raise RuntimeError("Stale guest xprocs")

    with tempfile.TemporaryDirectory() as d:
        cmd = machine(image(Path(d), inject, f"{app} {args.order} {args.repeats}"), log, args)
        if args.hvf:
            cmd[2] = cmd[2].replace("accel=tcg", "accel=hvf")
            cmd[4] = "host"
        with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True) as proc:
            try:
                if "QMP" not in json.loads(proc.stdout.readline()):
                    raise RuntimeError("No QMP greeting")
                qmp(proc, "qmp_capabilities")
                deadline = time.monotonic() + args.timeout
                while proc.poll() is None and time.monotonic() < deadline:
                    text = log.read_text(errors="replace")
                    if re.search(r"BENCH_FAIL|kernel panic|abort!!|segmentation fault|nsh: \w*Error:", text, re.I):
                        raise RuntimeError(f"Guest error, see {log}")
                    if re.search(r"BENCH_DONE .*\n", text):
                        return validate(text, app, args.order, args.repeats)
                    if "login:" in text:
                        break
                    time.sleep(.2)
                raise RuntimeError(f"No result, see {log}")
            finally:
                proc.terminate()
                try:
                    proc.wait(timeout=5)
                except subprocess.TimeoutExpired:
                    proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--binary", type=Path, default=NSH / "aarch64/bench/nshbench")
    parser.add_argument("--apps", nargs="+", choices=["xprocs", "switch"], default=["xprocs", "switch"])
    parser.add_argument("--order", choices=["all", "reverse", "batch-only"], default="all")
    parser.add_argument("--repeats", type=int, default=5)
    parser.add_argument("--timeout", type=int, default=180)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--hvf", action="store_true")
    args = parser.parse_args()
    if not 2 <= args.repeats <= 200:
        parser.error("--repeats must be in 2..200")
    args.output.mkdir(parents=True, exist_ok=True)
    for name in args.apps:
        run(name, args)
