#!/bin/sh
set -eu
test_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$test_dir/../../../../.." && pwd)
lib="$root/system/basic/libc/libewoksys/ewoksys"
out=$(mktemp -d "${TMPDIR:-/tmp}/ewok-md5.XXXXXX")
trap 'rm -rf "$out"' EXIT HUP INT TERM

build() {
    "${CC:-cc}" -std=gnu99 -Wall -Wextra -Werror -I "$lib/include" \
        -I "$root/kernel/platform/aarch64/arch/common/include" "$@"
}

build "$test_dir/stream_test.c" -o "$out/unit"
"$out/unit"
for cmd in md5 md5sum; do
    build "$root/system/basic/bin/$cmd/$cmd.c" "$lib/src/md5.c" -o "$out/$cmd"
done

cd "$out"
: > empty
printf 'a\000b\377' > binary
test "$(./md5 empty)" = d41d8cd98f00b204e9800998ecf8427e
test "$(./md5 binary)" = 0dd4df5b5be53b9566c53387ec9a7bac
test "$(./md5 abc)" = 900150983cd24fb0d6963f7d28e17f72
# An existing file takes precedence over its name as a literal.
cp binary abc
test "$(./md5 abc)" = 0dd4df5b5be53b9566c53387ec9a7bac
if ./md5 . > actual; then
    echo 'md5 accepted a directory' >&2
    exit 1
fi
test ! -s actual

./md5sum empty binary > sums
printf 'd41d8cd98f00b204e9800998ecf8427e  empty\n0dd4df5b5be53b9566c53387ec9a7bac  binary\n' > expected
cmp expected sums
./md5sum -c sums > actual
printf 'empty: OK\nbinary: OK\n' > expected
cmp expected actual
test "$(cat binary | ./md5sum)" = '0dd4df5b5be53b9566c53387ec9a7bac  -'
printf 'skipabc' > prefixed
{
    dd bs=4 count=1 of=/dev/null 2>/dev/null
    ./md5sum - -
} < prefixed > actual
printf '900150983cd24fb0d6963f7d28e17f72  -\nd41d8cd98f00b204e9800998ecf8427e  -\n' > expected
cmp expected actual
echo 'md5 and md5sum command tests: PASS'
