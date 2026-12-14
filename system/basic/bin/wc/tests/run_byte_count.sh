#!/bin/sh
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TEST_OUT=$(mktemp -d "${TMPDIR:-/tmp}/ewok-wc-byte-count.XXXXXX")
trap 'rm -rf "$TEST_OUT"' EXIT HUP INT TERM
export LC_ALL=C

"${CC:-cc}" -std=c99 -D_XOPEN_SOURCE=700 -Wall -Wextra -Werror \
    "$TEST_DIR/byte_count_test.c" -o "$TEST_OUT/unit_test"
"$TEST_OUT/unit_test"
"${CC:-cc}" -std=c99 -D_XOPEN_SOURCE=700 -Wall -Wextra -Werror \
    "$TEST_DIR/../wc.c" -o "$TEST_OUT/wc"

cd "$TEST_OUT"
awk 'BEGIN { for (i = 0; i < 10000; i++) print "alpha beta" }' > sample
printf '110000 sample\n' > expected
./wc -c sample > actual
cmp expected actual

printf ' 10000 110000 sample\n' > expected
./wc -lc sample > actual
cmp expected actual

printf '110000\n' > expected
cat sample | ./wc -c > actual
cmp expected actual

printf '109989\n' > expected
{
    dd bs=11 count=1 of=/dev/null 2>/dev/null
    ./wc -c
} < sample > actual
cmp expected actual

printf '%s\n' 'wc byte count command tests: PASS'
