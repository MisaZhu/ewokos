#!/bin/sh
# From the repository root, run sh system/basic/libs/quickjs/tests/run-host.sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d "${TMPDIR:-/tmp}/ewok-qjs.XXXXXXXX")
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=gnu11 -fno-strict-aliasing -D__ewokos__=1 -I. \
    tests/host.c quickjs.c libregexp.c libunicode.c dtoa.c \
    -pthread -lm -o "$tmp/host"
"$tmp/host"
echo "QuickJS-ng EwokOS host tests passed"
