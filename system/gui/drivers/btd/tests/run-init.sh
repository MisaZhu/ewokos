#!/bin/sh
# Compile the production mount, retry, command gate and loop up to the first
# transport poll against a simulated clock and controller. No device access.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
sed -n '
    /^static int  * _init_state/,/^#define BT_AUTOCONNECT_DEFER_MS/p
    /^static int bt_mounted(/,/^}/p
    /^static void bt_bringup_step(/,/^}/p
' ../btd.c > "$tmp/bringup.h"
sed -n '/^    cmd = argv\[0\];/,/^    if (strcmp(cmd, "help") == 0) {/ {
    /^    if (strcmp(cmd, "help") == 0) {/!p
}' ../btd.c > "$tmp/command.h"
sed -n '/^    bt_bringup_step();/,/^    while (bt_poll_once(0) > 0) {/ {
    /^    while (bt_poll_once(0) > 0) {/!p
}' ../btd.c > "$tmp/step.h"
for mode in 0 1; do
    "${HOSTCC:-cc}" -std=c99 -Wall -Wextra -Werror -DGK_BT_INIT_BACKOFF=$mode \
        -I"$tmp" init.c -o "$tmp/init"
    "$tmp/init"
done
