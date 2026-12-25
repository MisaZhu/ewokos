#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
for name in ff test_navigation; do
    "${CC:-cc}" -Wall -Wextra -Werror -fsanitize=address,undefined "$name.c" -o "$tmp/$name"
done
cd "$tmp"
ln -s ff fzf
./test_navigation
mkdir -p src/.hidden
printf 'int alpha; // note\033[31m\n' >src/demo.txt
echo secret >src/.hidden/demo.txt
test "$(./ff DmT)" = src/demo.txt
test "$(./ff -H DmT | wc -l)" -eq 2
test "$(printf 'hello\nhelp\n' | ./fzf -f hlp)" = help
echo 'PASS fuzzy search, ranking, hidden files, jump history, explicit directory priority and experiments'
python3 - <<'PY'
import os, pty, select, subprocess, termios
master, slave = pty.openpty()
initial = termios.tcgetattr(slave)
proc = subprocess.Popen(["./ff"], stdin=slave, stdout=subprocess.PIPE, stderr=slave)
def expect(pattern):
    data = b""
    while pattern not in data:
        assert select.select([master], [], [], 3)[0], data
        data += os.read(master, 8192)
try:
    expect(b"Files")
    os.write(master, b"dmt")
    expect(b"\x1b[36mint\x1b[0m alpha; \x1b[32m// note [31m\x1b[0m")
    os.write(master, b"\r")
    assert proc.communicate(timeout=3)[0].strip() == b"src/demo.txt"
    after = termios.tcgetattr(slave)
    after[3] &= ~getattr(termios, "PENDIN", 0)
    assert initial == after
    print("PASS live PTY filtering, preview, selection and terminal restore")
finally:
    if proc.poll() is None:
        proc.kill()
        proc.wait()
    os.close(master)
    os.close(slave)
PY
