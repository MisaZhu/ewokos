"""Send complete taps in one QMP packet and verify the keys delivered by XIM."""
import argparse
import json
from pathlib import Path
import re
import subprocess
import tempfile
import time

from test_nsh_gallery import click, image, machine, qmp, wait_for


def instrument(res):
    # Log only events the running application actually receives from xserverd.
    with (res / "runtime.js").open("a") as js:
        js.write("""
;(() => {
  const key = globalThis.keyEvent;
  globalThis.keyEvent = (value, down, ...mods) => {
    nativeLog("NSH_KEY " + value + " " + Number(down));
    return key(value, down, ...mods);
  };
})();
""")


def run(work, args):
    log = args.log.resolve()
    log.write_text("")
    command = machine(image(work, instrument), log, args)
    if args.hvf:
        command[2] = command[2].replace("accel=tcg", "accel=hvf")
        command[4] = "host"
    with subprocess.Popen(command, text=True, stdin=subprocess.PIPE, stdout=subprocess.PIPE) as proc:
        try:
            if "QMP" not in json.loads(proc.stdout.readline()):
                raise RuntimeError("No QMP greeting")
            qmp(proc, "qmp_capabilities")
            wait_for(proc, log, "NSH_GALLERY_READY", time.monotonic()+args.timeout)
            time.sleep(1)
            click(proc, 840, 426)
            text = "colorshello"
            expected = [(ord(c), down) for c in text for down in (1, 0)]
            events = [{"type":"key", "data":{"down":bool(down), "key":{"type":"qcode", "data":chr(code)}}}
                      for code, down in expected]
            qmp(proc, "input-send-event", events=events)
            time.sleep(4)
            received = [(int(c), int(d)) for c,d in re.findall(r"NSH_KEY (\d+) (\d+)", log.read_text(errors="replace"))]
            if received != expected:
                raise RuntimeError(f"Expected {expected}, got {received}")
            if f"No demo matches “{text}”" not in log.read_text(errors="replace"):
                raise RuntimeError("Gallery search field did not receive the complete text")
            print("NSH_KEYS_OK", len(received))
        finally:
            proc.terminate()
            try:
                proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                proc.kill()


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024)
    parser.add_argument("--timeout", type=int, default=240)
    parser.add_argument("--log", type=Path, required=True)
    parser.add_argument("--hvf", action="store_true")
    with tempfile.TemporaryDirectory() as tmp:
        run(Path(tmp), parser.parse_args())
