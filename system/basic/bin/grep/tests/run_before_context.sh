#!/bin/sh
set -eu
TEST_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
TEST_OUT=$(mktemp -d "${TMPDIR:-/tmp}/ewok-grep-before-context.XXXXXX")
trap 'rm -rf "$TEST_OUT"' EXIT HUP INT TERM
export LC_ALL=C

"${CC:-cc}" -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    "$TEST_DIR/before_context_test.c" -o "$TEST_OUT/unit_test"
"$TEST_OUT/unit_test"
"${CC:-cc}" -std=c99 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Werror \
    "$TEST_DIR/../grep.c" -o "$TEST_OUT/grep"

cd "$TEST_OUT"
awk 'BEGIN {
    for (i = 1; i <= 70; i++)
        printf "%s-%04d\n", (i == 24 || i == 28 || i == 55 ? "hit" : "row"), i
}' > log

# Context wraps before the first hit. The first two groups overlap.
awk 'BEGIN {
    for (i = 15; i <= 29; i++) emit(i)
    print "--"
    for (i = 46; i <= 56; i++) emit(i)
}
function emit(i) {
    if (i == 24 || i == 28 || i == 55)
        printf "%d:%d:hit-%04d\n", i, (i-1)*9, i
    else
        printf "%d-%d-row-%04d\n", i, (i-1)*9, i
}' > expected
./grep -n -b -B 9 -A 1 -F hit log > actual
cmp expected actual

# A no-match file must discard its context before scanning the next file.
awk 'BEGIN { for (i = 0; i < 20; i++) print "irrelevant" }' > miss
printf 'other before\nhit\nother after\n' > other
{
    awk 'BEGIN { for (i = 15; i <= 23; i++) printf "log-%d-row-%04d\n", i, i }'
    printf 'log:24:hit-0024\nlog-25-row-0025\ncut\nother-1-other before\nother:2:hit\nother-3-other after\n'
} > expected
./grep -n -B 9 -A 1 -m 1 --group-separator=cut -F hit log miss other > actual
cmp expected actual

printf 'first\000\000third\000hit\000' > records
printf '\000third\000hit\000' > expected
./grep -z -B 2 -F hit records > actual
cmp expected actual

printf '%s\n' 'grep before-context command tests passed'
