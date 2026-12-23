"""Exercise a real HTTP request and relative link with no host listener or external web access."""
import argparse
import json
from pathlib import Path
import re
import sys
import tempfile
import time

PORT = Path(__file__).resolve().parent
PAGES = {
    b"/a": b"<a href='/b'>Follow link</a>",
    b"/b": b"<h1>Second page</h1><p>HTTP received</p>",
}


def respond():
    # QEMU guestfwd starts one fixed responder per connection. No path is
    # ever mapped to a host file. Accept only the two fixture requests.
    line = sys.stdin.buffer.readline(2048).split()
    if len(line) != 3 or line[0] != b"GET" or line[1] not in PAGES:
        return 1
    for _ in range(64):
        if sys.stdin.buffer.readline(2048) in (b"\r\n", b"\n"):
            page = PAGES[line[1]]
            sys.stdout.buffer.write(b"HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n"
                                    b"Content-Length: %d\r\n\r\n" % len(page) + page)
            return 0
    return 1


def scenario(proc, work, _, timeout):
    from test_desktop import qmp, click
    if "QMP" not in json.loads(proc.stdout.readline()):
        raise RuntimeError("Missing QMP greeting")
    qmp(proc, "qmp_capabilities")
    serial = work / "serial.log"
    deadline = time.monotonic() + timeout

    def wait(marker):
        while proc.poll() is None and time.monotonic() < deadline:
            data = serial.read_text(errors="replace")
            if marker in data:
                return data
            time.sleep(.1)
        raise TimeoutError(marker)

    def key(*codes):
        qmp(proc, "send-key", keys=[dict(type="qcode", data=c) for c in codes],
            **{"hold-time": 45})
        time.sleep(.15)

    wait("EWWAYD_READY")
    click(proc, (94, 20))
    click(proc, (52, 490))
    wait("SHELL_PAGE 3")
    click(proc, (128, 168))
    data = wait("ONLINE_READY browser")
    x, y, w, _ = map(int, re.search(r"SHELL_WINDOW 14 1 (\d+) (\d+) (\d+) (\d+)", data).groups())
    key("ctrl", "l")
    for char in "http://10.0.2.100/a":
        key(*{":": ("shift", "semicolon"), "/": ("slash",), ".": ("dot",)}.get(char, (char,)))
    key("ret")
    for name, page in PAGES.items():
        wait(f"ONLINE_HTTP_OK {len(page)}\n")
        time.sleep(.4)
        qmp(proc, "screendump", filename=str(work / (name[1:].decode() + ".png")), format="png")
        if name == b"/a":
            click(proc, (x+70, y+160))
    click(proc, (x+w-12, y-12))
    wait("ONLINE_EXIT browser 0")
    print("PASS isolated HTTP, link navigation and close")


if __name__ == "__main__":
    if sys.argv[1:] == ["--respond"]:
        sys.exit(respond())
    from test_wayland_native import boot_image
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--image", type=Path, default=PORT / "system/root_aarch64_wayland.img")
    parser.add_argument("--kernel", type=Path, default=PORT / "kernel/kernel8.img")
    parser.add_argument("--hvf", action="store_true")
    parser.add_argument("--timeout", type=int, default=45)
    parser.add_argument("--output", type=Path, required=True)
    opts = parser.parse_args()
    opts.http_fixture = True
    with tempfile.TemporaryDirectory() as tmp:
        boot_image(opts, Path(tmp), scenario, opts.image)
