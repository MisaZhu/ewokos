#!/bin/sh
# Exercise the actual /dev/keyb0 consumer against the usbhostd mock endpoint.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
# Keep the USB drain, key translation, poll and read code, substituting only
# the OS connection, timing, notification and VFS boundaries.
sed -n '/^#define KEY_MOD_LCTRL/,/^static int set_report_id/{ /^static int set_report_id/!p; }
        /^static int loop(/,/^}/p' ../../hid_keybd/hid_keybd.c > "$tmp/reader.h"
# Rename the fixture entry point and give it an explicit return outside main.
sed 's/^int main(void)/int report_suite_main(void)/; /^int report_suite_main(void)/,$s/^}$/    return 0; }/' keyboard_report_test.c > "$tmp/fixture.h"
hid=../../../libs/hid
cc -std=c99 -Wall -Wextra -Werror -I. -I"$tmp" -I"$hid/include" \
    -I../../../libs/usb/include -I../../../../basic/libc/libewoksys/ewoksys/include \
    rvn_reader_test.c "$hid/src/hid_report.c" -o "$tmp/reader"
"$tmp/reader"
