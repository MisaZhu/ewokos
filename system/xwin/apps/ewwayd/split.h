#pragma once
/* All sizes include window decorations and are measured in physical pixels.
 * Rebuild the bounded binary tree from the stable leaf order on a topology
 * change. A branch is identified by the boundary between two leaves, so
 * ratios do not follow the stacking order as focus changes. */
typedef struct { int w,h; } minimum_t;
typedef struct { int x,y,w,h; } box_t;
typedef struct {
    box_t area;
    int start,end,cut,vertical,lo,hi,at;
} branch_t;
typedef struct {
    minimum_t minimum[CLIENTS];
    box_t boxes[CLIENTS];
    int group[CLIENTS],limit[CLIENTS],ratio[CLIENTS];
    branch_t branches[CLIENTS];
    int count,gap,smart;
} split_tree_t;

static inline int split_clamp(int n,int lo,int hi) {
    return n<lo ? lo:n>hi ? hi:n;
}

static inline minimum_t split_min(split_tree_t *t,int start,int end) {
    minimum_t m={0};
    for(int i=start;i<end;i++) {
        if(t->minimum[i].w>m.w) m.w=t->minimum[i].w;
        if(t->minimum[i].h>m.h) m.h=t->minimum[i].h;
    }
    return m;
}

static inline void split_build(split_tree_t *t,int start,int end,box_t area,int depth) {
    int cut=start+1;
    /* In smart mode a fourth pane divides the main column as well. */
    if(t->smart && !depth && end-start==4) cut=start+2;
    if(cut<end) {
        minimum_t a=split_min(t,start,cut), b=split_min(t,cut,end);
        int vertical=!depth || (!t->smart && area.w>=area.h);
        for(int pass=0;pass<2;pass++,vertical=!vertical) {
            int span=(vertical ? area.w:area.h)-t->gap;
            int lo=vertical ? a.w:a.h,hi=span-(vertical ? b.w:b.h);
            if(lo>hi) continue;
            int ratio=t->ratio[cut] ? t->ratio[cut]:500;
            int at=split_clamp(span*ratio/1000,lo,hi);
            t->branches[t->count++]=(branch_t){area,start,end,cut,vertical,lo,hi,at};
            box_t first=area,second=area;
            if(vertical) {
                first.w=at;
                second.x+=at+t->gap;
                second.w=span-at;
            } else {
                first.h=at;
                second.y+=at+t->gap;
                second.h=span-at;
            }
            split_build(t,start,cut,first,depth+1);
            split_build(t,cut,end,second,depth+1);
            return;
        }
    }
    /* No legal partition remains. Keep a stack of tabs in this leaf. */
    for(int i=start;i<end;i++) {
        t->boxes[i]=area;
        t->group[i]=start;
        t->limit[i]=end;
    }
}
