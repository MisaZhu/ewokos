"""Build a local boot bundle. No installation or device access."""
import argparse
from hashlib import sha256
import json
import re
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
    parser.add_argument("--p10", choices=("once", "persistent"),
                        help="build an opt-in supervised profile with Misa fallback")
    parser.add_argument("--desktop-v2-root", type=Path,
                        help="use verified 8gen3 root files etc/init.rd and bin/shell with --p10")
    args = parser.parse_args()
    if args.desktop_v2_root and not args.p10:
        parser.error("--desktop-v2-root requires --p10 once or persistent")
    src = Path(__file__).resolve().parent
    sdk = args.sdk.resolve()
    out = args.out.resolve()
    base = args.baseline.resolve()
    mt = base / "hardwares/qcom/8gen3/3rd/matebook/drivers/platform_touch/maintenance"
    # Reuse the exact one-shot guard and its negative tests from the board BSP.
    guard = checked(mt / "gk_once.c", "9684d732fb8f8e0ce53bb98d71b62527ec544570130509ecaa3d49cbdf814567")
    tests = checked(mt / "test_once.c", "0306e30e8cd97bf209a3d60158d6ca1937841df5947d03b4de5979068f5e9616")
    if args.desktop_v2_root:
        root = args.desktop_v2_root.resolve()
        original = checked(root / "etc/init.rd",
                           "7b6ac857efff6bcc945853c50640c3acce4f7c7411f6292f61d58e063a0d6f00")
        shell = (root / "bin/shell").read_bytes()
        if (len(shell) != 207256 or sha256(shell).hexdigest() !=
                "3b6e497699f29e7d9b822d555f3108a2862be181a97c3bf8a5e7442e1ac46f5d"):
            raise ValueError("unexpected Desktop 2 shell")
        # This release uses a root-owned shell, not the P3 uid-501 binary.
        guard = guard.replace("st.st_uid == 501", "st.st_uid == 0").replace("204608", "207256")
        tests = tests.replace("static int uid,", "static int shell_owner, uid,")
        tests = tests.replace("? 501 : 0", "? shell_owner : 0").replace("204608", "207256")
        stale = '    prepare(); shell_owner=501; assert(!attempt() && !spawned); shell_owner=0;\n'
        marker = '    prepare(); put(SHELL, "changed"'
        tests = tests.replace(marker, stale + marker)
    else:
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
    launcher, entry, service = "wlsession", "wl_once", "wl_once.rd"
    if args.p10:
        launcher, entry, service = "wl_session10", "wl_boot", "wl_boot.rd"
        fallback = [line for line in original.splitlines() if line.startswith("@") and
                    any(x in line for x in ("/drivers/xserverd", "/sbin/x/", "/bin/x/"))]
        if not fallback or not fallback[0].startswith("@/bin/ipcserv /drivers/xserverd") or (
                fallback[-1] != "@/bin/bgrun /bin/x/xsession misa"):
            raise ValueError("missing Misa fallback")
        # A foreground supervisor gates only desktop-specific commands.
        # Never run the common service stack twice.
        commands.remove("@/bin/bgrun /bin/wlsession")
        commands += ["@/bin/" + launcher, *fallback]
        profile = "\n".join(commands) + "\n"
        guard = guard.replace("int main(int argc", '#include "boot_policy.h"\nint main(int argc')
        guard = guard.replace("!consume()", "!select_wayland()")
        tests = tests.replace("assert(flushes == 2", 'if (!access("etc/wl_keep", F_OK)) '
                              "assert(!flushes && !syncs); else assert(flushes == 2")
        tests = tests.replace("    prepare(); uid = 1;", """
    prepare(); assert(!attempt() && !spawned);
    prepare(); put(LAUNCHER,"binary",0777); assert(!attempt() && !spawned);
    put(LAUNCHER,"binary",0755);
    prepare(); put(KEEP, "misa",0600); assert(!attempt() && !spawned);
    prepare(); put(KEEP, CHOICE,0666); assert(!attempt() && !spawned);
    prepare(); put(KEEP, CHOICE,0600);
    put(PROFILE, profile,0666); assert(!attempt() && !spawned);
    prepare(); put(PROFILE, "other",0644); assert(!attempt() && !spawned);
    prepare(); put(ENTRY, "other",0644); assert(!attempt() && !spawned);
    prepare(); put(COPY, "other",0644); assert(!attempt() && !spawned);
    prepare(); put(KEEP, CHOICE,0600); assert(attempt()==1 && waited==1 && !absent(ENTRY));
    assert(!unlink(path(KEEP)));
    prepare(); uid = 1;""")
        tests = tests.replace('assert(!rmdir("etc")', 'assert(!unlink(path(LAUNCHER))); assert(!rmdir("etc")')
    out.mkdir(mode=0o700)
    (out / "maintenance").mkdir()
    (out / "init0.rd").write_text(f"@/sbin/{entry}\n")
    (out / service).write_text(profile)
    (out / "gk_profile.inc").write_text("\n".join(json.dumps(c + "\n") for c in commands))
    (out / "gk_once.c").write_text(guard.replace("/sbin/gk_once", f"/sbin/{entry}")
                                   .replace("/etc/gk_ssh.rd", f"/etc/{service}"))
    (out / "test_once.c").write_text(tests.replace("gk_ssh.rd", service))
    for name in ("init0.rd", service):
        (out / "maintenance" / name).write_bytes((out / name).read_bytes())
    session = (src.parents[1] / "wlsession.c").read_text()
    if session.count("/apps/ewwayd/ewwayd native") != 1:
        raise ValueError("unexpected session launcher")
    if args.p10:
        session = "#define WL_P10_BOOT\n" + session
        if args.desktop_v2_root:
            session = "#define WL_GK_DESKTOP_V2\n" + session
    else:
        session = session.replace("/apps/ewwayd/ewwayd native", "/home/misa/wlnative/ewwayd gk-native")
    (out / "wlsession.c").write_text(session)

    def run(*argv):
        subprocess.run(argv, check=True, cwd=out)

    run("cc", "-Wall", "-Wextra", "-Werror", "-I", src, "test_once.c", "-o", "test_once")
    run("./test_once")
    if args.p10:
        defines = ["-DWL_GK_DESKTOP_V2"] if args.desktop_v2_root else []
        run("cc", "-Wall", "-Wextra", "-Werror", *defines,
            src / "test_supervisor.c", "-o", "test_supervisor")
        run("./test_supervisor")
    run("cc", "-Wall", "-Wextra", "-Werror", "-DWL_STATUS_HOST_TEST",
        src / "test_status.c", "-o", "test_status")
    run("./test_status")
    for name, source in ((entry, "gk_once.c"), (launcher, "wlsession.c"),
                         ("wl_status", src / "wl_status.c")):
        run("aarch64-none-elf-gcc", "-std=c99", "-D__ewokos__=1", "-Wall", "-Wextra",
            "-Werror", "-march=armv8-a", "-mno-outline-atomics", "-fPIC", "-O2",
            "-I", src, "-I", sdk / "include", "-c", source, "-o", name + ".o")
        run("aarch64-none-elf-ld", "-Ttext=100", name + ".o", "-o", name, "-L", sdk / "lib",
            "--start-group", *(["-lsocket"] if name == "wl_status" or (args.p10 and name == launcher) else []), "-lewoksys", "-lc", "-lgloss", "-lopenlibm", "--end-group")
    files = [entry, service, launcher, "wl_status", "init0.rd"]
    if args.p10 == "persistent":
        (out / "wl_keep").write_text("wayland-p10\n")
        files.append("wl_keep")
    if args.desktop_v2_root:
        # Reject an otherwise link-compatible old BSP SDK. Its process
        # table has a different UUID offset and a fixed task limit.
        disassembly = subprocess.check_output([
            "aarch64-none-elf-objdump", "-d", "--disassemble=proc_check_uuid",
            out / launcher], text=True)
        if ("<sys_get_max_task_num>" not in disassembly or
                not re.search(r"\bldr\s+w\d+,\s*\[x\d+,\s*#40\]", disassembly)):
            raise ValueError("Desktop 2 requires the Gaokun3 dynamic process-table ABI")
        # wl_status is a diagnostic tool, not a boot dependency.
        for name in files:
            if name == "wl_status":
                continue
            folder = "sbin" if name == entry else "bin" if name == launcher else "etc"
            dest = out / "stage" / folder / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes((out / name).read_bytes())
            dest.chmod(0o644 if folder == "etc" else 0o755)
        expected = [line for line in original.splitlines() if line.startswith("@")
                    and "/drivers/8gen3/pcied" not in line]
        expected.insert(next(i for i, line in enumerate(expected)
                             if "/drivers/xserverd" in line), "@/bin/" + launcher)
        if commands != expected or b"/apps/ewwayd/ewwayd gk-native\0" not in (out / launcher).read_bytes():
            raise ValueError("unexpected desktop launch profile")
    (out / "SHA256SUMS").write_text("".join(
        f"{sha256((out / name).read_bytes()).hexdigest()}  {name}\n" for name in files))


if __name__ == "__main__":
    main()
