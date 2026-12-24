#!/bin/sh
# Run the real deadline loop with deterministic worker wakeups.
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdint.h>
#include "xpace.h"
typedef uintptr_t ewokos_addr_t;
typedef struct { bool fps_async, visible; uint32_t update_requested; } info_t;
typedef struct { info_t *xinfo; bool ready, off_space, accept_ms; } xwin_t;
typedef struct { xwin_t *win_focus; bool sleeping; } x_t;
static unsigned locked, waits, ticks, input_pending, click, publish;
static uint64_t input_deadline;
static info_t info={true,true,0};
static void x_server_lock_enter(void) { assert(!locked++); }
static void x_server_lock_leave(void) { assert(locked--); }
static uint64_t x_now_us(void) { return ticks; }
static void proc_block_timeout(ewokos_addr_t token, uint32_t us) {
    assert(!locked && token==(uintptr_t)&input_pending && us && ++waits<110);
    if(click>ticks && click<=ticks+us) {
        ticks=click;
        input_pending=1; input_deadline=ticks+50000;
    } else ticks+=us;
    if(ticks>=publish)info.update_requested=1;
}
C
sed -n '/^static bool wait_for_present(/,/^}/p' xserver_dev.c
cat <<'C'
int main(void) {
    xwin_t w={.xinfo=&info,.ready=true};
    x_t x={.win_focus=&w};
    publish=20000;
    assert(!wait_for_present(16667,&x) && waits==1 && ticks==16667);
    click=18000;
    assert(wait_for_present(33334,&x) && ticks==20000 && waits==4);
    input_pending=1; input_deadline=ticks+50000;
    w.off_space=true;
    assert(!wait_for_present(24000,&x) && ticks==24000);
    input_pending=1; input_deadline=ticks+50000;
    x.win_focus=0;
    assert(!wait_for_present(26500,&x) && ticks==26500 && !locked);
    assert(!input_pending);
    /* Input just before a deadline, response two idle polls later. */
    x.win_focus=&w;
    w.off_space=false;
    info.update_requested=0;
    click=32900;
    publish=59000;
    assert(!wait_for_present(33000,&x) && input_pending);
    assert(!wait_for_present(49667,&x) && input_pending);
    assert(wait_for_present(66334,&x) && ticks==59667 && !input_pending);
    unsigned n=waits;
    assert(!wait_for_present(66334,&x) && waits==n+1);
    /* A non-rendering key must not cause indefinite probes. */
    click=67000;
    publish=200000;
    info.update_requested=0;
    assert(!wait_for_present(83000,&x) && input_pending);
    assert(!wait_for_present(100000,&x) && input_pending);
    assert(!wait_for_present(117000,&x));
    assert(!wait_for_present(134000,&x) && !input_pending);
    n=waits;
    assert(!wait_for_present(151000,&x) && waits==n+1);
    return 0;
}
C
} > "$d/wake.c"
cc -std=c99 -I. -Wall -Werror "$d/wake.c" -o "$d/wake"
"$d/wake"
echo PRESENT_WAKE_OK
