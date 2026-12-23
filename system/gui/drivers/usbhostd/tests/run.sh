#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -f "$tmp/report" "$tmp/snapshot" "$tmp/status" "$tmp/ports" "$tmp/hs2"; rmdir "$tmp"' EXIT
hid=../../../libs/hid
cc -std=c99 -Wall -Wextra -Werror -I"$hid/include" keyboard_snapshot_test.c -o "$tmp/snapshot"
"$tmp/snapshot"
cc -std=c99 -Wall -Wextra -Werror -I"$hid/include" -I../../../libs/usb/include keyboard_report_test.c \
    "$hid/src/hid_report.c" -o "$tmp/report"
"$tmp/report"
cc -std=c99 -Wall -Wextra -Werror -I"$hid/include" -I../../../libs/usb/include usb_status_test.c -o "$tmp/status"
"$tmp/status"
cc -std=c99 -Wall -Wextra -Werror usb_ports_test.c -o "$tmp/ports"
"$tmp/ports"
cc -std=c99 -Wall -Wextra -Werror usb_hs2_test.c -o "$tmp/hs2"
"$tmp/hs2"
