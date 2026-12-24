"""Boot an isolated X image and check the Native Shell window and IPC audit.

Build first with make -C porting.qemu/kernel QEMU_MEM=1024 and
make -C porting.qemu/system x NSH=yes. Requires mke2fs and qemu-system-aarch64.
"""
import argparse
import json
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import time

PORT = Path(__file__).resolve().parent


def prepare_sources(root, edit):
    resources = root / "apps/nsh/res"
    sources = PORT.parent / "system/xwin/apps/nsh/res"
    for name in ("App.tsx", "App.test.tsx", "Keyboard.tsx"):
        if (resources / name).read_bytes() != (sources / name).read_bytes():
            raise RuntimeError(f"Stale guest {name}, rebuild the X image with NSH=yes")
    if edit:
        # Only the disposable copy changes. Keep the original click sequence
        # and assert its new value both on the counter and in the history.
        for name, before, after in (
            ("App.tsx", "signal(0)", "signal(40)"),
            ("App.test.tsx", 'waitFor("• 1")', 'waitFor("• 41")'),
            ("App.test.tsx", 'toContain("1")', 'toContain("41")'),
        ):
            path = resources / name
            source = path.read_text(encoding="utf-8")
            if source.count(before) != 1:
                raise RuntimeError(f"Unexpected counter fixture in {name}: {before}")
            path.write_text(source.replace(before, after), encoding="utf-8")


def split_modules(resources):
    """Exercise relative imports, aliases and a cycle in the guest copy only."""
    path = resources / "App.tsx"
    source = path.read_text(encoding="utf-8")
    start = source.index("function Button(")
    end = source.index("function App()", start)
    if source.count("signal(0)") != 1:
        raise RuntimeError("Unexpected initial value in counter fixture")
    (resources / "Button.tsx").write_text(
        'import { Text, View } from "nsh";\nimport "./App.tsx";\nexport ' + source[start:end],
        encoding="utf-8")
    (resources / "value.ts").write_text(
        'export const state: { initial: number } = { initial: 0 };\n', encoding="utf-8")
    imports = (
        'import { Button } from "./Button.tsx";\n'
        'import { state } from "./value";\n'
        'import { state as second } from "./sub/../value.ts";\n'
        'if (state !== second) throw Error("Module cache identity mismatch");\n'
    )
    path.write_text(source[:start] + imports + source[end:].replace(
        "signal(0)", "signal(state.initial)"), encoding="utf-8")


def image(work, sync, edit, modules=False):
    root = work / "rootfs"
    shutil.copytree(PORT / "system/build_aarch64", root)
    if not (root / "apps/nsh/nsh").is_file():
        raise RuntimeError("Rebuild the X image with NSH=yes")
    prepare_sources(root, edit)
    if modules:
        split_modules(root / "apps/nsh/res")
    if sync:
        settings = root / "etc/x/x.json"
        config = json.loads(settings.read_text())
        config["fps_async"] = 0
        settings.write_text(json.dumps(config))
    init = root / "etc/init.rd"
    session = "@/bin/bgrun /bin/session -r -t /dev/tty0"
    profile = init.read_text()
    if profile.count(session) != 1 or "/drivers/xserverd" not in profile:
        raise RuntimeError("Expected the virt X startup profile")
    # Run on the serial console after X has launched. Invoke session
    # directly, because bgrun joins argv and discards the inner quotes.
    # origin-kernel keeps the upstream kernel, so there is no IPC audit
    # service or keyed frame transport to run after the smoke command.
    init.write_text(profile.replace(session, "") +
                    '\n@/bin/sleep 4\n@/bin/session -t /dev/tty0 '
                    '"/apps/nsh/nsh --smoke"\n')
    disk = work / "nsh.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I", "128",
                    "-d", root, disk, "512M"], check=True)
    return disk


def run(work, memory, timeout, sync, edit=False, modules=False):
    disk = image(work, sync, edit, modules)
    log = work / "serial.log"
    command = [
        "qemu-system-aarch64", "-M", "virt,highmem=on,gic-version=3,accel=tcg",
        "-cpu", "max", "-m", str(memory), "-smp", "4", "-display", "none",
        "-serial", f"file:{log}", "-monitor", "none", "-device", "ramfb",
        "-kernel", PORT / "kernel/kernel8.img",
        "-drive", f"file={disk},format=raw,id=blk0,if=none",
        "-device", "virtio-blk-device,drive=blk0", "-nic", "none",
        "-device", "virtio-tablet-device", "-device", "virtio-keyboard-device",
        "-audiodev", "none,id=snd", "-device", "virtio-sound-device,audiodev=snd",
    ]
    with subprocess.Popen(command) as proc:
        try:
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline and proc.poll() is None:
                if log.exists() and b"login:" in log.read_bytes():
                    break
                time.sleep(0.2)
        finally:
            proc.terminate()
    output = log.read_text(errors="replace") if log.exists() else ""
    print(output)
    if modules:
        for name in ("App.tsx", "Button.tsx", "value.ts"):
            if output.splitlines().count(f"nsh: loaded /apps/nsh/res/{name}") != 1:
                raise SystemExit(f"Expected exactly one module load for {name}")
    return verify(output, sync)


def verify(output, sync):
    # Without kernel IPC transport NSH falls back to the shared-memory
    # presentation path: async when fps_async is enabled, blocking otherwise.
    expected = "present=legacy" if sync else "present=async"
    markers = ("IPC_IO_FRAME=0", expected, "NSH_SMOKE_OK", "login:")
    markers += tuple(f"nsh: loaded /apps/nsh/res/{name}"
                     for name in ("compiler.js", "runtime.js", "App.tsx", "App.test.tsx"))
    if (not all(s in output for s in markers)
            or any(s in output for s in ("NSH_SMOKE_FAIL", "abort!!"))):
        raise SystemExit("Native Shell guest test failed or timed out")
    presses = re.findall(r"NSH TSX press (\d+) pixels=([0-9a-fA-F]+)\b", output)
    if [number for number, _ in presses] != ["1", "2", "3"]:
        raise SystemExit(f"Expected three TSX button presses, got {presses}")
    frames = [int(value, 16) for _, value in presses]
    if any(a == b for a, b in zip(frames, frames[1:])):
        raise SystemExit("Successive TSX button presses rendered identical pixels")
    return frames


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--memory", type=int, default=1024, help="kernel QEMU_MEM in MiB")
    parser.add_argument("--timeout", type=int, default=90)
    parser.add_argument("--sync", action="store_true",
                        help="disable fps_async in the temporary image and check blocking legacy presentation")
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--modules", action="store_true",
                      help="boot once with relative TSX and TS imports in the temporary copy")
    mode.add_argument("--edit-tsx", action="store_true",
                      help="also boot with initial count 40 in the temporary TSX and compare frames")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as tmp:
        original = run(Path(tmp), args.memory, args.timeout, args.sync, modules=args.modules)
    if args.modules:
        print("NSH_MODULES_OK")
    if args.edit_tsx:
        with tempfile.TemporaryDirectory() as tmp:
            edited = run(Path(tmp), args.memory, args.timeout, args.sync, edit=True)
        if any(a == b for a, b in zip(original, edited)):
            raise SystemExit("Editing TSX did not change every corresponding counter frame")
        print("NSH_TSX_EDIT_OK")
