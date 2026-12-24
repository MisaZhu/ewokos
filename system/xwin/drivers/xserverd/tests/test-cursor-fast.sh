#!/bin/sh
# Test the fast-path decisions without a framebuffer.
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
{
cat <<'C'
#include <assert.h>
#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>
typedef struct { int x,y; } pos_t;
typedef struct { int type, saved, img_busy, img; pos_t old_pos,cpos; } cursor_t;
typedef struct { int active; void* g; int cursor_pending_num,flush_inflight,display; } x_display_t;
typedef struct {
    x_display_t displays[1];
    uint32_t current_display;
    int show_cursor;
    struct { int busy; } mouse_state;
    struct { int win_drag,drag_state; } current;
    cursor_t cursor;
} x_t;
enum { CURSOR_MOUSE=1, CURSOR_TOUCH, DRAW=2 };
static bool x_is_hide_cursor_on_win(x_t* x) { (void)x; return false; }
static bool display_busy(int* d) { return *d; }
C
sed -n '/^bool x_cursor_redraw_now(/,/^    \/\*saved == NULL/p' xrepaint.c | sed '1s/^bool /int /; $d'
cat <<'C'
    return DRAW;
}
int main(void) {
    x_t x={.show_cursor=1,.cursor={.type=CURSOR_MOUSE,.img=1,.saved=1}};
    x_display_t* d=&x.displays[0];
    d->active=1; d->g=&x;
#define CHECK(v) assert(x_cursor_redraw_now(&x,0)==v)
    CHECK(true);
    x.cursor.saved=0; CHECK(DRAW);
    x.cursor.saved=1; x.cursor.type=CURSOR_TOUCH; CHECK(DRAW);
    x.cursor.type=CURSOR_MOUSE; x.cursor.img=0; CHECK(DRAW);
    x.cursor.img=1; x.mouse_state.busy=1; CHECK(DRAW);
    x.mouse_state.busy=0; d->cursor_pending_num=2; CHECK(DRAW);
    d->cursor_pending_num=6; CHECK(false);
    d->cursor_pending_num=0; x.cursor.cpos.x=20; CHECK(DRAW);
    x.current.win_drag=x.current.drag_state=1; CHECK(false);
    x.current.drag_state=0; CHECK(DRAW);
    d->flush_inflight=1; CHECK(false);
}
C
} > "$d/check.c"
cc -std=c99 -Wall -Werror "$d/check.c" -o "$d/check"
"$d/check"
echo CURSOR_FAST_OK
