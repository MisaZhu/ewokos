/* cc -std=c99 tests/frame-scheduler.c -o /tmp/nsh-frames && /tmp/nsh-frames */
#include "../frame_scheduler.h"
#include <assert.h>

int main(void) {
    nsh_frame_t a={0}, b={0};
    assert(!nsh_can_submit(&a,true,false));
    nsh_invalidate(&b,FRAME_UNUSED);
    assert(!nsh_can_submit(&b,true,false));
    nsh_invalidate(&a,FRAME_COMPONENT);
    nsh_invalidate(&a,FRAME_PAINT);
    nsh_invalidate(&a,FRAME_COMPONENT);
    assert(a.flags==(FRAME_COMPONENT|FRAME_PAINT));
    assert(!nsh_can_submit(&a,false,false));
    assert(!nsh_can_submit(&a,true,true));
    assert(nsh_can_submit(&a,true,false));
    for(int i=0;i<10;i++){
        nsh_begin_paint(&a);
        assert(!a.flags);
        nsh_invalidate(&a,FRAME_LAYOUT);
        nsh_invalidate(&a,FRAME_UNUSED);
        assert(nsh_continue_paint(&a,false));
        assert(!nsh_can_submit(&a,true,false));
        a.painted=false;
        assert(nsh_can_submit(&a,true,false));
        assert(!nsh_can_submit(&b,true,false));
    }
    nsh_begin_paint(&a);
    assert(nsh_continue_paint(&a,true));
    a.painted=false;
    assert(nsh_can_submit(&a,true,false));
    nsh_begin_paint(&a);
    assert(!nsh_continue_paint(&a,false));
    a.painted=false;
    assert(!nsh_can_submit(&a,true,false));
}
