"""Verify shell prompts, language metadata and failure colors in real Foot PTYs."""
from pathlib import Path
import shutil
import tempfile
import time

from test_desktop import W, H, qmp
from test_wayland_native import boot
from test_wayland_p17_keys import Seat, arguments

CONFIG = """
add_newline = false
format = "$directory$git_branch$package$cmd_duration$line_break$character"
[directory]
style = "bold #4bbde9"
[git_branch]
style = "#e483d7"
[package]
style = "#eac362"
[cmd_duration]
min_time = 700
style = "#bd93f9"
[character]
success_symbol = "[OK>](#49db83)"
error_symbol = "[ERR>](#fe485e)"
"""


def exercise(proc, work, _, timeout):
    seat = Seat(proc, work, timeout)
    start = seat.key("alt", "ret")
    seat.wait("FOOT_START backend=ewokos", start)
    seat.wait("P18_PTY rows=21 cols=126 verified=1 slot=0", start)
    time.sleep(.7)

    def command(text):
        for c in text:
            if c.isupper() or c == "_":
                seat.key("shift", "minus" if c == "_" else c.lower())
            else:
                seat.key({" ": "spc", "/": "slash", "-": "minus", "=": "equal"}.get(c, c))
        return seat.key("ret")

    def check(name, *colors):
        path = work / "prompt.ppm"
        deadline = time.monotonic() + min(timeout, 8)
        while True:
            seat.log()
            time.sleep(.3)
            qmp(proc, "screendump", filename=str(path), format="ppm")
            pixels = path.read_bytes().split(b"\n", 3)[3]
            if len(pixels) != W * H * 3:
                raise RuntimeError("Unexpected framebuffer dimensions")
            # Scope to the terminal content, excluding the toolbar and wallpaper.
            area = pixels[3 * W * 292:3 * W * 1216]
            missing = [c for c in colors if area.count(bytes.fromhex(c)) < 4]
            if not missing:
                seat.shot(name)
                return area
            if time.monotonic() > deadline:
                raise RuntimeError(f"{name} missing colors {missing}")

    if work.name == "default":
        check("home", "24dfc4", "35d450")
        command("cd demo")
        check("project", "24dfc4", "feabf2", "5dc5f8", "e9e836")
        command("nosuchcmd")
        check("error", "ff4d51")
        command("starship prompt --status 1 --cmd-duration 2432")
        check("cli", "e3c401")
        command("export EW_STARSHIP=0")
        command("clear")
        time.sleep(.5)
        legacy = check("legacy")
        if bytes.fromhex("24dfc4") in legacy or bytes.fromhex("35d450") in legacy:
            raise RuntimeError("Starship was not disabled")
        command("export EW_STARSHIP=1")
        check("restored", "24dfc4", "35d450")
        print("PASS default prompt and command failure")
    else:
        check("home", "4bbde9", "49db83")
        command("cd demo")
        check("project", "e483d7", "eac362")
        command("cd missing")
        check("builtin-error", "fe485e")
        command("sleep 1")
        check("duration", "bd93f9")
        seat.wait("TMUX_ATTACH", command("tmux"))
        check("tmux", "00cd00", "4bbde9", "e483d7", "eac362", "49db83")
        command("nosuchcmd")
        check("pane-error", "fe485e")
        seat.wait("TMUX_STOP", command("exit"))
        print("PASS TOML, repo, package, builtin failure, duration and tmux")


if __name__ == "__main__":
    args = arguments()
    base = args.output
    with tempfile.TemporaryDirectory() as folder:
        tmp = Path(folder)
        args.root = shutil.copytree(args.root, tmp / "root")
        home = args.root / "home/misa"
        project = home / "demo"
        (project / ".git").mkdir(parents=True)
        (project / ".git/HEAD").write_text("ref: refs/heads/feature/desktop\n")
        (project / "package.json").write_text('{"name":"demo","version":"1.2.3"}')
        for mode in ("default", "custom"):
            work = tmp / mode
            work.mkdir()
            args.output = base / mode
            if mode == "custom":
                (home / ".config").mkdir(exist_ok=True)
                (home / ".config/starship.toml").write_text(CONFIG)
            boot(args, work, exercise)
