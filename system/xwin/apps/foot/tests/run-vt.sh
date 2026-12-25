#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
check() {
    "${CXX:-c++}" -std=c++14 -I. -g -Wall -Wextra -Wpedantic -Werror \
        -fsanitize=address,undefined -fno-sanitize-recover=all "$1" -o "$work/test"
    "$work/test"
}
check tests/vt.cpp

# Run the existing grid contract for both backends. Only the default red
# differs. Keep the fallback test unchanged in the NSH tree.
check ../nsh/tests/p26-grid.cpp
sed -e '/^#include ".*TerminalGrid.h"/c\
#include "FootGrid.h"' -e 's/using Grid=TerminalGrid;/using Grid=Ewok::FootGrid;/' \
    -e 's/0x1e4505a/0x1f62b5a/' ../nsh/tests/p26-grid.cpp > "$work/foot.cpp"
grep -q 'using Grid=Ewok::FootGrid;' "$work/foot.cpp"
check "$work/foot.cpp"
