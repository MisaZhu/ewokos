#!/bin/sh
# Drive the real flush routines against a simulated daemon and graph.
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
mkdir "$tmp/graph"
cat >"$tmp/graph/graph.h" <<'HDR'
#include <stdint.h>
#include <stdbool.h>
typedef struct { int32_t x,y,w,h; } grect_t;
typedef struct { int w,h; } graph_t;
HDR
{
    sed -n '/^#define DISPLAY_FLUSH_BUSY_WAIT_MAX /p;
            /^int display_flush(/,/^}/p;
            /^display_ctrl_t\* display_ctrl(/,/^}/p;
            /^bool display_busy(/,/^}/p' ../src/display.c
} >"$tmp/flush.h"
${CC:-cc} -I"$tmp" -I../include -std=c11 -Wall -Wextra -Werror test-flush.c -o "$tmp/test"
"$tmp/test"
