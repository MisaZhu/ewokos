"""Run NSH standard utility vectors using the real AArch64 native modules."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile
import time

from test_nsh_gallery import PORT, image, machine, qmp

NSH = PORT.parent / "system/xwin/apps/nsh"


def prepare(res):
    for name in ("standard.js", "standard-web.js"):
        if (res / name).read_bytes() != (NSH / "res" / name).read_bytes():
            raise RuntimeError(f"Rebuild with NSH=yes to refresh {name}")
    with (res / "runtime.js").open("a") as out:
        out.write("\n;" + (NSH / "tests/utilities.js").read_text())
        out.write("""
const install=globalThis.installStandard;
globalThis.installStandard=modules=>{
  install(modules);
  checkUtilities(modules).catch(e=>nativeLog("NSH_UTIL_ERROR "+e+" "+e.stack));
};
""")


def run(args, work):
    log = args.log.resolve()
    log.write_text("")
    command = machine(image(work, prepare), log, args)
    if args.hvf:
        command[2] = command[2].replace("accel=tcg", "accel=hvf")
        command[4] = "host"
    with subprocess.Popen(command, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            if "QMP" not in json.loads(proc.stdout.readline()):
                raise RuntimeError("No QMP greeting")
            qmp(proc, "qmp_capabilities")
            end = time.monotonic()+args.timeout
            while time.monotonic() < end and proc.poll() is None:
                text = log.read_text(errors="replace")
                if "NSH_UTIL_ERROR" in text or "abort!!" in text:
                    break
                if "NSH_UTIL_DONE " in text and "NSH_GALLERY_READY" in text:
                    print(*[s for s in text.splitlines() if "NSH_UTIL_" in s], sep="\n")
                    return
                time.sleep(.2)
            raise RuntimeError(f"Utility checks failed. Inspect {log}")
        finally:
            proc.terminate()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--log", type=Path, default=Path("utilities.log"))
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=160)
    with tempfile.TemporaryDirectory() as tmp:
        run(parser.parse_args(), Path(tmp))
