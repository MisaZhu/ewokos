#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir -p "$tmp/.config/foot"
"${CXX:-c++}" -std=c++17 -Wall -Wextra -Werror -fsanitize=address,undefined config.cpp -o "$tmp/config"
(cd "$tmp" && HOME="$tmp" ./config)
node ../../nsh/tests/foot-keys.js
node ../../nsh/tests/p14-resize.js terminal
