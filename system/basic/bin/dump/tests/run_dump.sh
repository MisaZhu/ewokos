#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/ewok-dump.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM

"${CC:-cc}" -std=gnu99 -O1 -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    "$here/dump_test.c" -o "$out/test"
"$out/test"
