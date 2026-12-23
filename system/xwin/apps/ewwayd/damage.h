#ifndef EWWAYD_DAMAGE_H
#define EWWAYD_DAMAGE_H
#include <stdint.h>

/* Half-open, bounded rectangles. Clamp before narrowing wire coordinates.
 * An overflowed list stays full until the next successful consumption. */
enum { DAMAGE_LIMIT=16 };
typedef struct { grect_t rect[DAMAGE_LIMIT]; unsigned n; int full; } damage_t;

static inline grect_t intersection(grect_t a,grect_t b) {
    if(a.w<=0 || a.h<=0 || b.w<=0 || b.h<=0) return (grect_t){0};
    int64_t x=a.x>b.x ? a.x:b.x, y=a.y>b.y ? a.y:b.y;
    int64_t r=(int64_t)a.x+a.w, s=(int64_t)b.x+b.w;
    int64_t t=(int64_t)a.y+a.h, u=(int64_t)b.y+b.h;
    if(r>s) r=s;
    if(t>u) t=u;
    if(r<=x || t<=y) return (grect_t){0};
    return (grect_t){x,y,r-x,t-y};
}

static inline void damage_add(damage_t *d,grect_t r,int w,int h) {
    if(d->full) return;
    r=intersection(r,(grect_t){0,0,w,h});
    if(!r.w) return;
    for(unsigned i=0;i<d->n;) {
        grect_t b=d->rect[i];
        if(r.x>b.x+b.w || b.x>r.x+r.w || r.y>b.y+b.h || b.y>r.y+r.h) {
            ++i;
            continue;
        }
        int x=r.x<b.x ? r.x:b.x, y=r.y<b.y ? r.y:b.y;
        int right=r.x+r.w>b.x+b.w ? r.x+r.w:b.x+b.w;
        int bottom=r.y+r.h>b.y+b.h ? r.y+r.h:b.y+b.h;
        r=(grect_t){x,y,right-x,bottom-y};
        d->rect[i]=d->rect[--d->n];
        i=0;
    }
    if(d->n==DAMAGE_LIMIT || (r.w==w && r.h==h)) d->full=1;
    else d->rect[d->n++]=r;
}

static inline void damage_expand(damage_t *d,int w,int h) {
    if(d->full) {
        d->rect[0]=(grect_t){0,0,w,h};
        d->n=1;
    }
}
#endif
