"""Build a local one-boot bundle. No installation or device access."""
import argparse
from hashlib import sha256
import json
from pathlib import Path
import subprocess


def checked(path, digest):
    data = path.read_bytes()
    if sha256(data).hexdigest() != digest:
        raise ValueError(f"unexpected baseline: {path.name}")
    return data.decode("ascii")


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("--baseline", type=Path, required=True)
    parser.add_argument("--sdk", type=Path, required=True)
    parser.add_argument("--out", type=Path, required=True)
    args = parser.parse_args()
    src = Path(__file__).resolve().parent
    sdk = args.sdk.resolve()
    out = args.out.resolve()
    base = args.baseline.resolve()
    mt = base / "hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/maintenance"
    # Reuse the exact one-shot guard and its negative tests from the board BSP.
    guard = checked(mt / "gk_once.c", "9684d732fb8f8e0ce53bb98d71b62527ec544570130509ecaa3d49cbdf814567")
    tests = checked(mt / "test_once.c", "0306e30e8cd97bf209a3d60158d6ca1937841df5947d03b4de5979068f5e9616")
    original = checked(base / "dist/gaokun3-touch-production/init.original",
                       "a95ae77ee32f55f84fff37a8f6637d5f60273a20d873bbacc1956a204c9327c2")
    commands = []
    for line in original.splitlines():
        if not line.startswith("@") or "/drivers/8gen3/pcied" in line:
            continue
        if "/drivers/xserverd" in line:
            commands.append("@/bin/bgrun /bin/wlsession")
        elif "/sbin/x/" not in line and "/bin/x/" not in line:
            commands.append(line)
    profile = "\n".join(commands) + "\n"
    if commands.count("@/bin/bgrun /bin/wlsession") != 1 or "/sbin/sshd 22" not in profile:
        raise ValueError("missing session or sshd")
    out.mkdir(mode=0o700)
    (out / "maintenance").mkdir()
    (out / "init0.rd").write_text("@/sbin/wl_once\n")
    (out / "wl_once.rd").write_text(profile)
    (out / "gk_profile.inc").write_text("\n".join(json.dumps(c + "\n") for c in commands))
    (out / "gk_once.c").write_text(guard.replace("/sbin/gk_once", "/sbin/wl_once")
                                   .replace("/etc/gk_ssh.rd", "/etc/wl_once.rd"))
    (out / "test_once.c").write_text(tests.replace("gk_ssh.rd", "wl_once.rd"))
    for name in ("init0.rd", "wl_once.rd"):
        (out / "maintenance" / name).write_bytes((out / name).read_bytes())
    session = (src.parents[1] / "wlsession.c").read_text()
    if session.count("/apps/ewwayd/ewwayd native") != 1:
        raise ValueError("unexpected session launcher")
    (out / "wlsession.c").write_text(session.replace("/apps/ewwayd/ewwayd native",
                                                     "/home/misa/wlnative/ewwayd gk-native"))

    def run(*argv):
        subprocess.run(argv, check=True, cwd=out)

    run("cc", "-Wall", "-Wextra", "-Werror", "test_once.c", "-o", "test_once")
    run("./test_once")
    run("cc", "-Wall", "-Wextra", "-Werror", "-DWL_STATUS_HOST_TEST",
        src / "test_status.c", "-o", "test_status")
    run("./test_status")
    for name, source in (("wl_once", "gk_once.c"), ("wlsession", "wlsession.c"),
                         ("wl_status", src / "wl_status.c")):
        run("aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-Wall", "-Wextra",
            "-Werror", "-march=armv8-a", "-mno-outline-atomics", "-fPIC", "-O2",
            "-I", sdk / "include", "-c", source, "-o", name + ".o")
        run("aarch64-none-elf-ld", "-Ttext=100", name + ".o", "-o", name, "-L", sdk / "lib",
            "--start-group", *(["-lsocket"] if name == "wl_status" else []), "-lewoksys", "-lc", "-lgloss", "-lopenlibm", "--end-group")
    files = ["wl_once", "wl_once.rd", "wlsession", "wl_status", "init0.rd"]
    (out / "SHA256SUMS").write_text("".join(
        f"{sha256((out / name).read_bytes()).hexdigest()}  {name}\n" for name in files))


if __name__ == "__main__":
    main()
