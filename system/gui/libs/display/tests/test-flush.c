#include <assert.h>
#include <stdio.h>
#include <display/display.h>

static display_ctrl_t ctrl;
static int sleeps, release_at, copies, sends;
static void usleep(unsigned us) {
    assert(us == 1000);
    if(++sleeps == release_at)
        __atomic_store_n(&ctrl.busy, 0, __ATOMIC_RELEASE);
}
static int vfs_flush(int fd, bool wait) {
    assert(fd == 3 && wait && !ctrl.busy);
    sends++;
    return 0;
}
static void graph_blt(graph_t* src, int x, int y, int w, int h,
                      graph_t* dst, int dx, int dy, int dw, int dh) {
    assert(src != dst && x == dx && y == dy && w == dw && h == dh);
    assert(!ctrl.busy && w == 10 && h == 5);
    copies++;
}
#include "flush.h"

int main(void) {
    graph_t cache = {50,40}, fb = {50,40};
    display_t d = {.ctrl=&ctrl, .fd=3, .cache_g=&cache, .g=&fb};
    ctrl.dirty_num = 1;
    ctrl.dirty[0] = (grect_t){1,2,10,5};
    ctrl.busy = 1;
    assert(display_flush(&d,false) == 1);
    assert(!sleeps && !copies && !sends);
    assert(display_flush(&d,true) == 1);
    assert(sleeps == DISPLAY_FLUSH_BUSY_WAIT_MAX && !copies && !sends);
    assert(ctrl.busy && ctrl.dirty_num == 1);
    /* An observed release on the final permitted sleep must succeed. */
    release_at = 2 * DISPLAY_FLUSH_BUSY_WAIT_MAX;
    assert(display_flush(&d,true) == 0);
    assert(sleeps == release_at && copies == 1 && sends == 1);
    assert(display_flush(&d,true) == 0);
    assert(sleeps == release_at && copies == 2 && sends == 2);
    puts("DISPLAY_FLUSH_OK skip timeout final-wake idle");
}
