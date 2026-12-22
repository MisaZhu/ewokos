#!/bin/sh
# Compile the real poll, readiness and composite loops against a fake clock.
# Publish precisely between polling and compositing, without timer races.
set -eu
cd "$(dirname "$0")/.."
src=${XSERVER_SRC:-.}
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
typedef struct {int x,y,w,h;} grect_t;
#define accept_damage(w) ((void)0)
typedef struct { int shm_id; } graph_t;
typedef struct {
    grect_t wsr;
    int update_requested, visible, display_index, style, winr, ws_g_buffer_shm_id;
} info_t;
typedef struct xwin {
    info_t* xinfo;
    struct xwin* next;
    bool ready, off_space, dirty, frame_dirty, frame_full, shadow_valid, backdrop_valid;
    bool damage_used;
    struct {uint32_t count; grect_t rects[16];} damage;
    bool frost_mask_valid;
    struct { bool valid; } frost_coverage;
    uint64_t accept_ms, not_ready_ms, repaint_req_ms;
} xwin_t;
typedef struct { xwin_t* win_head; struct { xwin_t* win_drag; } current; } x_t;
typedef struct { int type; struct { struct { int event; } window; } value; } xevent_t;
static int motion, covered, commits, abandoned, retries;
static uint64_t tick=100;
static graph_t front={42};
static void x_update_commit(x_t* x, xwin_t* w) {
    if(w->xinfo->update_requested) commits++;
    w->accept_ms=0;
    w->xinfo->update_requested=0;
}
#define kernel_tic_ms(p) (tick++)
#define win_comp_src(w) (&front)
#define x_motion_owns(w) motion
#define overview_active(d) false
#define x_repaint_req(x,d) ((void)0)
#define win_dirty(x,w) ((w)->dirty=true)
#define x_accept_abandon(x,w) (++abandoned)
#define x_push_event(x,w,ev) (++retries)
#define XEVT_WIN 1
#define XEVT_WIN_REPAINT 2
#define covered_by_opaque_win(...) covered
#define win_src_stable(...) true
#define x_now_us() 0
#define draw_win(a,b,c,d) ((void)(d),0)
#define XWIN_STYLE_FROST 1
#define FPS_GLASS 1
#define refresh_shadows_above(...) ((void)0)
#define x_repaint_add_dirty(...) ((void)0)
#define x_phase(p,t) ((void)(t))
C
sed -n '/^#define X_NOT_READY_TIMEOUT_MS/p' "$src/xserver.h"
sed -n '/^#define X_ACCEPT_TIMEOUT_MS/p; /^static void x_accept_update(/,/^}/p; /^void x_poll_updates(/,/^}/p' "$src/xwin.c"
sed -n '/^static bool all_win_ready(/,/^}/p' "$src/xrepaint.c"
cat <<'C'
static void composite(x_t* x) {
    int display_index=0;
    struct { bool dirty; int frame_kind; } d={true,0}, *display=&d;
    bool paint_retry=false, do_flush=false;
    xwin_t* moving=NULL;
C
sed -n '/^void x_repaint(/,$p' "$src/xrepaint.c" | sed -n '/^    xwin_t\* win = x->win_head;/,/^    if(full_start)/{ /if(full_start)/!p; }'
cat <<'C'
    (void)paint_retry;
    (void)do_flush;
}
int main(void) {
    info_t info={.visible=true};
    xwin_t win={.xinfo=&info};
    x_t x={.win_head=&win};
    motion=1;
    x_poll_updates(&x);
    info.update_requested=1;
    composite(&x);
    assert(info.update_requested && !win.ready && !commits);
    assert(all_win_ready(&x) && win.not_ready_ms==100);
    x_poll_updates(&x);
    assert(win.ready && !info.update_requested && commits==1);
    assert(info.ws_g_buffer_shm_id==42 && !win.not_ready_ms);
    motion=0;
    for(covered=0;covered<2;covered++) {
        info.update_requested=1;
        composite(&x);
        assert(info.update_requested);
        x_poll_updates(&x);
        assert(!abandoned && win.accept_ms);
        composite(&x);
        assert(!info.update_requested && commits==2+covered);
    }
    motion=1;
    win.ready=false;
    for(unsigned i=0;i<300;i++) {
        x_poll_updates(&x);
        assert(all_win_ready(&x));
    }
    assert(retries==1);
    puts("PRESENT_OK");
}
C
} > "$t/test.c"
${CC:-cc} -O1 -std=c11 -fsanitize=address,undefined -Wall -Werror "$t/test.c" -o "$t/test"
"$t/test"
