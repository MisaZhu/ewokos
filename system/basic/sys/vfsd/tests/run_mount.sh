#!/bin/sh
set -eu
here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../../../../.." && pwd)
out=$(mktemp -d "${TMPDIR:-/tmp}/ewok-mount.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM
"${CC:-cc}" -std=c11 -O1 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I"$root/system/basic/libc/libewoksys/ewoksys/include" \
    -I"$root/kernel/platform/aarch64/arch/common/include" \
    "$here/mount_owner_test.c" -o "$out/mount_owner"
"$out/mount_owner"
