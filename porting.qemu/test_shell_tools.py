"""Exercise real shell tools in a disposable, network-free AArch64 guest."""
import argparse
from pathlib import Path
import re
import shutil
import subprocess
import tempfile

from test_txiki import BASIC, PORT, run


def verify(root, kernel, work):
    tree = work / "root"
    shutil.copytree(BASIC, tree / "etc")
    files = """etc/passwd etc/group etc/crontab etc/sudoers
        drivers/virt/ttyd drivers/logd drivers/piped drivers/timerd drivers/ramfsd
        drivers/nulld bin/bgrun bin/session bin/ipcserv bin/login bin/shell bin/echo
        bin/pwd sbin/sessiond sbin/init sbin/core sbin/boot sbin/vfsd sbin/switchroot
        sbin/sudod sbin/sdfsd sbin/cron""".split()
    tools = "ls eza lt lsa lta fd rg bat tldr ff fzf yt-dlp btop".split()
    for name in files + ["bin/" + tool for tool in tools]:
        dest = tree / name
        dest.parent.mkdir(parents=True, exist_ok=True)
        shutil.copy2(root / name, dest)
    home = tree / "home/root"
    for folder in ["omarchy/src", ".private", "bin"]:
        (home / folder).mkdir(parents=True)
    # The boot script runs as sys. Only its disposable fixture home is writable.
    home.chmod(0o777)
    (home / "omarchy/src/person.rb").write_text("class Controller\nend\n")
    (home / ".private/hidden.rb").write_text("private\n")
    shutil.copy2(root / "bin/echo", home / "bin/localtool")
    checks = [
        ("export HOME=/home/root; cd /home/root; pwd", "/home/root"),
        ("bin/localtool explicit-path", "explicit-path"),
        ("./bin/localtool dot-path", "dot-path"),
        ("localtool should-not-run", "not found!"),
        ("ls", "omarchy"),
        ("eza", "omarchy"),
        ("lt", "src"),
        ("lsa", ".private"),
        ("lta", "hidden.rb"),
        ("ff --filter prsn", "person.rb"),
        ("echo octopus | fzf -f otp", "octopus"),
        ("fd person.rb", "person.rb"),
        ("fd hidden.rb . -H", "hidden.rb"),
        ("rg Controller omarchy/", "class Controller"),
        ("bat omarchy/src/person.rb", "class Controller"),
        ("tldr tar", "tar "),
        ("cd ~/omarchy/src; cd ..; pwd", "/home/root/omarchy"),
        ("export TRY_DATE=2028-02-29; try smoke; pwd", "/Work/tries/2028-02-29-smoke"),
        ("yt-dlp --help", "yt-dlp"),
        ("btop -V", "EwokOS compatible"),
        ("btop --once -f btop", "PID  PPID"),
        ("btop --update 0", "Usage: btop"),
    ]
    script = "".join(f"@echo CHECK-{i}-BEGIN\n@{cmd.replace('; ', '; @')}\n"
                     for i, (cmd, _) in enumerate(checks))
    (tree / "etc/tools").write_text(script + "@echo CHECK-END\n")
    init = tree / "etc/init.rd"
    init.write_text(init.read_text().replace(
        "@/bin/bgrun /bin/session -r -t /dev/tty0",
        '@/bin/session -t /dev/tty0 "/bin/shell /etc/tools"'))
    image = work / "tools.img"
    subprocess.run(["mke2fs", "-q", "-F", "-t", "ext3", "-b", "4096", "-I",
                    "128", "-d", tree, image, "64M"], check=True)
    output = run(work, kernel, image, 60, False)
    print(output)
    text = re.sub(r"\x1b\[[0-9;]*m", "", output)
    sections = re.split(r"CHECK-(?:\d+-BEGIN|END)", text)
    if len(sections) != len(checks) + 2:
        raise RuntimeError("incomplete shell transcript")
    failures = [cmd for (cmd, token), body in zip(checks, sections[1:])
                if token not in body or (token != "not found!" and "not found!" in body)]
    snapshot = sections[1 + next(i for i, (cmd, _) in enumerate(checks) if cmd.startswith("btop --once"))]
    if not (re.search(r"CPU [0-9.]+% \(4 cores\)", snapshot) and
            re.search(r"Memory [0-9]+ / [1-9][0-9]* KiB", snapshot) and
            re.search(r"Disk read [0-9]+ B/s write [0-9]+ B/s", snapshot) and
            re.search(r"\d+ +\d+ +.* +btop\s*$", snapshot) and "sdfsd" not in snapshot):
        raise RuntimeError(f"Invalid btop snapshot {snapshot!r}")
    if failures:
        raise RuntimeError(f"missing command results {failures}")
    print(f"PASS {len(checks)} shell scenarios")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, default=PORT / "system/build_aarch64_wayland")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as folder:
        verify(args.root, args.kernel, Path(folder))
