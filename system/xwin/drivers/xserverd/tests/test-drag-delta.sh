#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
d=$(mktemp -d)
trap 'rm -rf "$d"' EXIT
{
cat <<'C'
#include <stdbool.h>
#include <stdlib.h>
#include <assert.h>
typedef struct { int x,y; } gpos_t;
typedef struct { gpos_t old_pos, pos_delta; bool drag_started; } x_current_t;
C
sed -n '/^static void drag_delta(/,/^}/p' xinput.c
cat <<'C'
int main(void) {
    x_current_t s={.old_pos={80,40}};
    drag_delta(&s,s.old_pos,true);
    drag_delta(&s,(gpos_t){83,37},false);
    assert(!s.drag_started && !s.pos_delta.x && !s.pos_delta.y);
    for(int i=8;i>=-8;i--) {
        drag_delta(&s,(gpos_t){80+i,40-i},false);
        assert(s.drag_started && s.pos_delta.x==i && s.pos_delta.y==-i);
    }
    drag_delta(&s,s.old_pos,true);
    assert(!s.drag_started && !s.pos_delta.x && !s.pos_delta.y);
    drag_delta(&s,(gpos_t){80,36},false);
    assert(s.drag_started && s.pos_delta.y==-4);
    /* A release at a new location must use the final delta. */
    drag_delta(&s,(gpos_t){82,41},false);
    assert(s.pos_delta.x==2 && s.pos_delta.y==1);
    drag_delta(&s,s.old_pos,false);
    assert(s.drag_started && !s.pos_delta.x && !s.pos_delta.y);
}
C
} > "$d/delta.c"
cc -std=c11 -Wall -Werror "$d/delta.c" -o "$d/delta"
"$d/delta"
echo DRAG_DELTA_OK
