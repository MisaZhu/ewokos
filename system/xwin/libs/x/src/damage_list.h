#ifndef X_DAMAGE_LIST_H
#define X_DAMAGE_LIST_H
#include "flip_damage.h"

static inline grect_t damage_union(grect_t a, grect_t b) {
    int l=a.x<b.x?a.x:b.x, t=a.y<b.y?a.y:b.y;
    int r=a.x+a.w>b.x+b.w?a.x+a.w:b.x+b.w;
    int d=a.y+a.h>b.y+b.h?a.y+a.h:b.y+b.h;
    return (grect_t){l,t,r-l,d-t};
}

static inline uint64_t damage_area(grect_t a) {
    return (uint64_t)a.w*a.h;
}

/* Reject stale staging across workspace swaps, including synchronous
 * presents. Invalid dimensions cannot reach the union arithmetic. */
static inline void damage_add(xwin_t *w, const grect_t *input, int width, int height) {
    xdamage_t *list=&w->damage_list;
    int id=w->xinfo->ws_g_shm_id;
    w->damage_staged=true;
    if(w->damage_full || !flip_damage_valid(input,width,height) ||
       (list->count && (id!=w->damage_ws_g_id ||
                        !flip_damage_valid(&w->damage_rect,width,height)))) {
        w->damage_full=true;
        return;
    }
    w->damage_ws_g_id=id;
    grect_t r=*input;
    w->damage_rect=list->count ? damage_union(w->damage_rect,r) : r;
    /* Never publish overlapping clips (the server may blend alpha).
       Also merge adjacent pairs when doing so costs no extra pixels. */
    for(uint32_t i=0;i<list->count;) {
        grect_t a=list->rects[i], both=damage_union(a,r);
        bool overlaps=r.x<a.x+a.w && a.x<r.x+r.w && r.y<a.y+a.h && a.y<r.y+r.h;
        if(overlaps || damage_area(both)<=damage_area(a)+damage_area(r)) {
            r=both;
            list->rects[i]=list->rects[--list->count];
            i=0;
        } else i++;
    }
    if(list->count==X_DAMAGE_MAX) {
        list->count=0;
        r=w->damage_rect;
    }
    list->rects[list->count++]=r;
}

static inline bool damage_can_publish(const xwin_t *w, int width, int height) {
    return w->damage_staged && !w->damage_full && w->damage_list.count &&
        w->damage_ws_g_id==w->xinfo->ws_g_shm_id &&
        flip_damage_valid(&w->damage_rect,width,height);
}

/* ws_g2 must still hold the previous publication. A direct, synchronous,
 * first or rebuilt frame cannot use that baseline. */
static inline bool damage_can_copy(const xwin_t *w,int width,int height) {
    return w->handoff_version && w->handoff_version==w->damage_list.version &&
        w->damage_list.count && flip_can_patch(w,width,height);
}

static inline void damage_publish(xwin_t *w, xdamage_t *trailer, bool flip) {
    xdamage_t *list=&w->damage_list;
    if(!++list->version)++list->version;
    w->handoff_version=flip?list->version:0;
    xinfo_t *info=w->xinfo;
    trailer->version=list->version;
    trailer->count=0;
    if(damage_can_publish(w,info->wsr.w,info->wsr.h)) {
        info->ws_damage=w->damage_rect;
        trailer->count=list->count;
        for(uint32_t i=0;i<list->count;i++)trailer->rects[i]=list->rects[i];
        info->ws_damage_valid=list->count>1?X_DAMAGE_LIST:1;
    } else info->ws_damage_valid=0;
    list->count=0;
    w->damage_staged=w->damage_full=false;
    w->damage_rect=(grect_t){0,0,0,0};
}
#endif
