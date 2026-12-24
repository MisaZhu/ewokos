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
/* native_init caps the combined display width at 16384 pixels. */
enum { SPLIT_MAX_SIDE=16384 };
typedef struct {
    minimum_t minimum[CLIENTS];
    unsigned short height[SPLIT_MAX_SIDE+1];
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

/* Smallest width at this height and smallest height at this width.
 * These are independent bounds, not a rectangle. A recursive subtree
 * peels one leaf at a time, keeping any tabs in its last pane. For each
 * width store the least height needed by the suffix. Updating backwards
 * keeps a single scratch row even with 32 windows. */
static inline minimum_t split_need(split_tree_t *t,int start,int end,int panes,box_t area) {
    int tail=start+panes-1;
    minimum_t m=split_min(t,tail,end);
    if(panes==1) return m;
    int gap=t->gap;
    if(panes==2) {
        minimum_t a=t->minimum[start];
        int w=a.w+m.w+gap,h=a.h+m.h+gap;
        return (minimum_t){h<=area.h ? (a.w>m.w ? a.w:m.w):w,
                           w<=area.w ? (a.h>m.h ? a.h:m.h):h};
    }
    unsigned short *height=t->height;
    int width=area.w;
    minimum_t none={width+1,area.h+1};
    if(width>SPLIT_MAX_SIDE || area.h>SPLIT_MAX_SIDE) return none;
    for(int w=m.w;w<=width;w++) height[w]=m.h;
    for(int i=tail-1;i>=start;i--) {
        minimum_t a=t->minimum[i];
        int side=a.w+gap;
        int low=a.w>m.w ? a.w:m.w;
        for(int w=width;w>=low;w--) {
            int stacked=height[w]+gap+a.h;
            if(w-side>=m.w) {
                int beside=height[w-side];
                if(beside<a.h) beside=a.h;
                if(beside<stacked) stacked=beside;
            }
            height[w]=stacked>area.h ? area.h+1:stacked;
        }
        if(low>width || height[width]>area.h) return none;
        while(height[low]>area.h) low++;
        m=(minimum_t){low,height[width]};
    }
    return m;
}

/* Maximize visible panes before applying the preferred axis and ratio.
 * Only Smart's four-window root has two nontrivial children. Otherwise
 * the first pane is always a single leaf. Once a split fits, its children
 * need no search for a smaller pane count. */
static inline void split_place(split_tree_t *t,int start,int end,box_t area,int depth,int panes) {
    int pair=t->smart && !depth && end-start==4;
    int cut=start+(pair ? 2:1);
    for(;panes>=2;panes--) {
        int left=pair && panes>2 ? 2:1;
        for(;left>=1 && panes-left<=end-cut;left--) {
            minimum_t a=split_need(t,start,cut,left,area);
            minimum_t b=split_need(t,cut,end,panes-left,area);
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
                split_place(t,start,cut,first,depth+1,left);
                split_place(t,cut,end,second,depth+1,panes-left);
                return;
            }
        }
    }
    /* No legal partition remains. Keep a stack of tabs in this leaf. */
    for(int i=start;i<end;i++) {
        t->boxes[i]=area;
        t->group[i]=start;
        t->limit[i]=end;
    }
}

static inline void split_build(split_tree_t *t,int start,int end,box_t area,int depth) {
    split_place(t,start,end,area,depth,end-start);
}
