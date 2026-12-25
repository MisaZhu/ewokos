#!/bin/sh
# Exercise the real shared driver accounting code without booting EwokOS.
set -eu
cd "$(dirname "$0")"
work=$(mktemp -d "${TMPDIR:-/tmp}/ewok-activity.XXXXXX")
trap 'rm -rf "$work"' EXIT HUP INT TERM
"${CC:-cc}" -std=c99 -g -O1 -Wall -Wextra -Werror -pthread \
    -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I../ewoksys/include activity.c -o "$work/test"
"$work/test"
