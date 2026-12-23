#ifndef EWWAYD_GK_INPUT_H
#define EWWAYD_GK_INPUT_H

#include <stdint.h>

/* Same 6-byte edge records as platform_touch/frame_queue.h. The controller
 * already reports landscape coordinates. displayd owns scanout rotation. */
typedef struct { uint16_t state,x,y; } gk_record_t;
typedef struct {
    int xmax,ymax,xoff,yoff,xrev,yrev,swap;
    unsigned remaining,seen,down;
    int primary,dragging,origin_x,origin_y;
} gk_touch_t;

static inline int gk_axis(int sample,int offset,int range,int pixels,int reverse) {
    int v=sample-offset;
    if(v<0) v=0;
    if(v>range) v=range;
    int x=v*pixels/range;
    if(reverse) x=pixels-x;
    return x>=pixels ? pixels-1:x;
}

typedef void (*gk_pointer_fn)(int x,int y,int state);
enum { GK_DOWN, GK_DRAG, GK_UP };
static inline void gk_cancel(gk_touch_t *s,gk_pointer_fn send) {
    if(s->dragging) send(-1,-1,GK_UP);
    s->primary=-1;
    s->dragging=0;
}

/* Single-pointer emulation. Defer the down for a stationary finger until
 * release so a controller CANCEL or a second contact cannot become a tap. */
static inline void gk_record(gk_touch_t *s,gk_record_t r,int w,int h,gk_pointer_fn send) {
    if(r.state==0x8000) {
        if(s->remaining || !r.x || r.x>10) {
            gk_cancel(s,send);
            s->down=0;
        }
        s->remaining=r.x<=10 ? r.x:0;
        s->seen=0;
        return;
    }
    unsigned slot=r.state&255,act=(r.state&0x7f00)>>8;
    if(!s->remaining || !(r.state&0x8000) || slot>=10 || act<1 || act>4 ||
       (s->seen&(1u<<slot))) {
        gk_cancel(s,send);
        s->remaining=s->down=0;
        return;
    }
    unsigned bit=1u<<slot;
    s->remaining--;
    s->seen|=bit;
    int x=gk_axis(s->swap?r.y:r.x,s->xoff,s->xmax,w,s->xrev);
    int y=gk_axis(s->swap?r.x:r.y,s->yoff,s->ymax,h,!s->yrev);
    if(act==1) {
        if(s->down) gk_cancel(s,send);
        else {
            s->primary=slot;
            s->origin_x=x;
            s->origin_y=y;
        }
        s->down|=bit;
    } else if(act==2 && s->primary==(int)slot) {
        int dx=x-s->origin_x,dy=y-s->origin_y;
        if(!s->dragging && (dx>8 || dx< -8 || dy>8 || dy< -8)) {
            send(s->origin_x,s->origin_y,GK_DOWN);
            s->dragging=1;
        }
        if(s->dragging) send(x,y,GK_DRAG);
    } else if(act>=3) {
        s->down&=~bit;
        if(s->primary!=(int)slot) return;
        if(act==4) gk_cancel(s,send);
        else {
            if(!s->dragging) send(s->origin_x,s->origin_y,GK_DOWN);
            send(x,y,GK_UP);
            s->primary=-1;
            s->dragging=0;
        }
    }
}
#endif
