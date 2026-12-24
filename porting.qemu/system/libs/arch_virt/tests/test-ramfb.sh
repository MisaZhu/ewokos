#!/bin/sh
# Exercise the production page logic with a deterministic fake fw_cfg sink.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/ewoksys"
for f in dma mmio kernel_tic proc; do : > "$tmp/ewoksys/$f.h"; done
cat > "$tmp/ewoksys/dispinfo.h" <<'HDR'
#include <stdint.h>
typedef uintptr_t ewokos_addr_t;
typedef struct {
    uint32_t width, height, vwidth, vheight, depth, pitch, size, size_max;
    uintptr_t pointer;
} disp_info_t;
HDR
${CC:-cc} -std=gnu11 -Wall -Wextra -Werror -Wno-unused-parameter -I"$tmp" -I../include test-ramfb.c -o "$tmp/test"
"$tmp/test"
"$tmp/test" single
