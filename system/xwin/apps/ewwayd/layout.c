#include "wm.h"
#include "shell.h"
#include "services.h"
#include "native.h"
#include "chrome.h"
#include "app-layout.h"
#include "split.h"
#include <stdlib.h>

int wm_spaces=4,wm_modes[WM_SPACES],wm_ratios[WM_SPACES];

/* Activation changes z-order, never the order of the leaves. */
static peer_t *order[CLIENTS];
static int total;
_Static_assert((int)WM_SPACES==(int)SPACE_COUNT && (int)CLIENTS==(int)SPACE_CUTS,
               "workspace record dimensions must match the layout tree");
static int scroll[WM_SPACES][CLIENTS];
typedef struct {
    branch_t branch;
    int primary,head;
} divider_t;
static divider_t handles[CLIENTS],moving;
static int handle_count,dragging,preview;
static split_tree_t tree;
static peer_t *leaves[CLIENTS];

static peer_t *primary(peer_t *p) {
    while(p && p->conn->parent) p=p->conn->parent;
    return p;
}

void wm_track(peer_t *p,int add) {
    connection_t *c=p->conn;
    if(add) {
        c->layout_head=wm_output_at(p->x+p->w/2);
        order[total++]=p;
    } else {
        for(int i=0;i<total;i++) if(order[i]==p) {
            memmove(order+i,order+i+1,(--total-i)*sizeof(*order));
            break;
        }
        c->tab_hidden=c->tab_count=c->tile_choice=0;
        c->tile=(grect_t){0};
    }
}

static int larger(int x,int y) { return x>y ? x:y; }

static minimum_t minimum(peer_t *p) {
    connection_t *c=p->conn;
    app_layout_t a=app_layout(c->app);
    return (minimum_t){larger(dp(a.min_w),c->min_w),larger(dp(a.min_h),c->min_h)+tile_title_height()};
}

static int eligible(peer_t *p,box_t area) {
    connection_t *c=p->conn;
    app_layout_t a=app_layout(c->app);
    minimum_t m=minimum(p);
    if(!wm_modes[wm_space] || c->parent || c->minimized || c->tile_choice<0 ||
       !a.tile || (a.floating && !c->tile_choice)) return 0;
    return m.w<=area.w && m.h<=area.h && (!c->max_w || c->max_w>=m.w) &&
           (!c->max_h || c->max_h>=m.h-tile_title_height());
}

/* Focus follows the active column. Only configure columns intersecting
 * the viewport, so off-screen windows need no additional pixel buffers. */
static void columns(int head,int n,int active,box_t area) {
    int width=dp(480);
    for(int i=0;i<n;i++) {
        app_layout_t a=app_layout(leaves[i]->conn->app);
        width=larger(width,tree.minimum[i].w);
        int ideal=(area.h-tile_title_height())*a.aspect_w/a.aspect_h;
        if(ideal>dp(620)) ideal=dp(620);
        width=larger(width,ideal);
    }
    int slots=split_clamp((area.w+tree.gap)/(width+tree.gap),1,n);
    int first=split_clamp(scroll[wm_space][head],0,n-slots);
    if(active>=0) first=split_clamp(first,larger(0,active-slots+1),active);
    scroll[wm_space][head]=first;
    int span=area.w+tree.gap;
    for(int i=0;i<n;i++) {
        int col=split_clamp(i-first,0,slots-1);
        int x=col*span/slots;
        tree.boxes[i]=(box_t){area.x+x,area.y,(col+1)*span/slots-x-tree.gap,area.h};
        tree.group[i]=i<first || i>=first+slots ? -1:i;
        tree.limit[i]=i+1;
    }
}

static void hide_tab(peer_t *p,int hidden) {
    if(!hidden || p->conn->tab_hidden) return;
    for(int j=0;j<wm_count;j++) {
        peer_t *q=wm_stack[j];
        if(primary(q)!=p) continue;
        if(q->conn->popup.pixels) {
            queue(q,q->id[POP_ROLE],1,NULL,0);
            popup_clear(q);
        }
        input_leave(q);
    }
}

static void arrange(int head,peer_t *target) {
    grect_t r=framed_bounds(wm_output(head));
    int top=top_margin(),bottom=r.y+r.h==desktop_h ? dock_margin():0;
    box_t area={r.x,r.y+top,r.w,r.h-top-bottom};
    int mode=wm_modes[wm_space],n=0,active=-1;
    for(int i=0;i<total;i++) {
        peer_t *p=order[i];
        connection_t *c=p->conn;
        if(c->workspace!=wm_space || c->layout_head!=head) continue;
        if(!eligible(p,area)) {
            c->tab_hidden=c->tab_count=0;
            if(c->mode==WM_TILED) wm_layout(p,WM_NORMAL,-1);
            if(c->previous==WM_TILED) c->previous=WM_NORMAL;
            continue;
        }
        if(p==target) active=n;
        tree.minimum[n]=minimum(p);
        leaves[n++]=p;
    }
    if(!n) return;
    tree.count=0;
    tree.gap=tile_gap();
    tree.smart=mode==WM_SMART;
    if(mode==WM_SCROLL || (tree.smart && n>4 && p17_mode_current()!=2)) columns(head,n,active,area);
    else {
        for(int i=0;i<n;i++)
            tree.ratio[i]=shell_layout.nested[wm_space][head][i];
        tree.ratio[tree.smart && n==4 ? 2:1]=wm_ratios[wm_space];
        /* Tablet uses one or two panes. The second is a tab group when
         * a third client arrives. The normal minimum-size rules still apply. */
        if(p17_mode_current()==2) {
            tree.smart=0;
            tree.ratio[1]=wm_ratios[wm_space];
            split_place(&tree,0,n,area,0,n>1 ? 2:1);
        } else split_build(&tree,0,n,area,0);
        for(int j=0;j<tree.count;j++) handles[handle_count++]=(divider_t){tree.branches[j],!j,head};
    }
    for(int i=0;i<n;i++) {
        peer_t *p=leaves[i];
        connection_t *c=p->conn;
        int a=tree.group[i],b=tree.limit[i],selected=a;
        if(a>=0 && b-a>1) {
            if(active>=a && active<b) selected=active;
            else for(int j=a;j<b;j++) if(!leaves[j]->conn->tab_hidden) { selected=j; break; }
        }
        int hidden=selected!=i;
        box_t box=tree.boxes[i];
        grect_t tile={box.x,box.y+tile_title_height(),box.w,box.h-tile_title_height()};
        if(c->max_w && tile.w>c->max_w) tile.w=c->max_w;
        if(c->max_h && tile.h>c->max_h) tile.h=c->max_h;
        tile.h=shell_input_height(p,tile,tree.minimum[i].h-tile_title_height());
        int changed=c->tab_hidden!=hidden || memcmp(&c->tile,&tile,sizeof(tile));
        hide_tab(p,hidden);
        c->tab_count=a<0 ? 0:b-a;
        c->tab_index=i-a;
        c->tab_group=a;
        c->tab_hidden=hidden;
        c->tile=tile;
        if(!hidden && (c->mode==WM_NORMAL || c->mode==WM_TILED) &&
           (changed || c->mode!=WM_TILED)) wm_layout(p,WM_TILED,head);
        klog("P14_TILE space=%d mode=%d app=%u x=%d y=%d w=%d h=%d hidden=%d\n",
             wm_space+1,mode,c->app,tile.x,tile.y,tile.w,tile.h,hidden);
    }
}

void wm_reflow(peer_t *reveal) {
    if(!shell_enabled()) return;
    int heads=1;
#ifndef EWWAYD_LEGACY
    if(native_mode) heads=split_clamp(native_count(),1,SPACE_OUTPUTS);
#endif
    handle_count=0;
    wm_divider_cancel();
    for(int i=0;i<heads;i++) arrange(i,primary(reveal));
    redraw=1;
}

void wm_detach(peer_t *p) {
    p=primary(p);
    if(!p) return;
    p->conn->tile_choice=-1;
    p->conn->tab_hidden=p->conn->tab_count=0;
    if(p->conn->mode==WM_TILED) wm_layout(p,WM_NORMAL,-1);
    wm_reflow(p);
}

int wm_float_toggle(void) {
    peer_t *p=primary(focus);
    if(!p || !wm_modes[wm_space] || !app_layout(p->conn->app).tile) return 0;
    if(p->conn->mode==WM_TILED) wm_detach(p);
    else if(p->conn->mode==WM_NORMAL) {
        p->conn->tile_choice=1;
        wm_reflow(p);
        if(p->conn->mode!=WM_TILED) return 0;
    } else return 0;
    return 1;
}

int wm_set_mode(int mode) {
    if(mode<WM_FLOAT || mode>WM_SMART) return 0;
    if(mode!=wm_modes[wm_space]) {
        desktop_cancel();
        wm_modes[wm_space]=mode;
        for(int i=0;i<total;i++) {
            peer_t *p=order[i];
            if(p->conn->workspace!=wm_space || p->conn->parent) continue;
            p->conn->tile_choice=0;
            if(p->conn->mode==WM_LEFT || p->conn->mode==WM_RIGHT)
                wm_layout(p,WM_NORMAL,-1);
        }
        wm_reflow(focus);
        shell_save_layout();
    }
    klog("P14_MODE space=%d mode=%d\n",wm_space+1,mode);
    return 1;
}

int wm_set_spaces(int count) {
    if(count<1 || count>WM_SPACES) return 0;
    for(int i=0;i<total;i++) if(order[i]->conn->workspace>=count) return 0;
    if(count==wm_spaces) return 1;
    if(wm_space>=count) wm_switch(count-1,0);
    for(int j=count;j<wm_spaces;j++) {
        wm_modes[j]=WM_FLOAT;
        wm_ratios[j]=0;
        memset(shell_layout.nested[j],0,sizeof(shell_layout.nested[j]));
        memset(scroll[j],0,sizeof(scroll[j]));
    }
    wm_spaces=count;
    shell_save_layout();
    return 1;
}

static int position_of(peer_t *p) {
    for(int i=0;i<total;i++) if(order[i]==p) return i;
    return -1;
}

/* A side drop beside one tile rejoins the split instead of covering
 * half the other client. Preview and commit use the same constrained
 * ratio. A floating utility or a larger tree retains ordinary snapping. */
int wm_snap_pair(peer_t *p,int head,int side,grect_t *preview) {
    if(!p17_enabled() || (side!=WM_LEFT && side!=WM_RIGHT) ||
       !wm_modes[wm_space] || wm_modes[wm_space]==WM_SCROLL ||
       p->conn->parent || p->conn->layout_head!=head || !app_layout(p->conn->app).tile)
        return 0;
    grect_t r=framed_bounds(wm_output(head));
    int bottom=r.y+r.h==desktop_h ? dock_margin():0;
    box_t area={r.x,r.y+top_margin(),r.w,r.h-top_margin()-bottom};
    int index=position_of(p),other=-1;
    if(index<0) return 0;
    for(int i=0;i<total;i++) {
        connection_t *c=order[i]->conn;
        if(i==index || c->workspace!=wm_space || c->layout_head!=head || !eligible(order[i],area)) continue;
        if(other>=0 || c->mode!=WM_TILED) return 0;
        other=i;
    }
    if(other<0) return 0;
    minimum_t a=minimum(p),b=minimum(order[other]);
    int width=r.w-tile_gap(),left=side==WM_LEFT;
    if(width<a.w+b.w || a.h>area.h ||
       (p->conn->max_w && p->conn->max_w<a.w) ||
       (p->conn->max_h && p->conn->max_h<a.h-tile_title_height())) return 0;
    if(preview) {
        int ratio=wm_ratios[wm_space];
        int cut=split_clamp(width*(ratio ? ratio:500)/1000,left ? a.w:b.w,width-(left ? b.w:a.w));
        *preview=(grect_t){left ? r.x:r.x+cut+tile_gap(),area.y,left ? cut:width-cut,area.h};
        return 1;
    }
    if((index<other)!=left) {
        order[index]=order[other];
        order[other]=p;
    }
    p->conn->tile_choice=1;
    wm_reflow(p);
    return 1;
}

static int navigate(peer_t *p,peer_t *q,int swap) {
    if(!q || p==q) return 0;
    if(swap) {
        int i=position_of(p),j=position_of(q);
        if(i<0 || j<0) return 0;
        connection_t *a=p->conn,*b=q->conn;
        if(a->mode==WM_TILED && (b->mode==WM_TILED || b->tab_hidden)) {
            int head=a->layout_head;
            a->layout_head=b->layout_head;
            b->layout_head=head;
            order[i]=q;
            order[j]=p;
            wm_reflow(p);
        } else if(!a->mode && !b->mode && !b->tab_hidden) {
            int x=p->x,y=p->y;
            p->x=q->x; p->y=q->y;
            q->x=x; q->y=y;
            scene_constrain(p); scene_constrain(q);
            redraw=1;
        } else return 0;
    } else set_focus(q);
    klog("P14_FOCUS app=%u swap=%d\n",focus ? primary(focus)->conn->app:0,swap);
    return 1;
}

static int step(int delta,int swap,int tabs) {
    peer_t *p=primary(focus);
    int start=position_of(p);
    if(start<0) start=delta>0 ? -1:0;
    for(int j=1;j<=total;j++) {
        peer_t *q=order[(start+total+(delta>0 ? j:-j))%total];
        connection_t *c=q->conn;
        if(c->workspace!=wm_space || c->parent || c->minimized) continue;
        /* Bounds may differ within one group due to client limits or
         * keyboard insets. The identity is local to its output. */
        if(tabs && (!p || c->tab_count<2 || p->conn->layout_head!=c->layout_head ||
                    p->conn->tab_group!=c->tab_group)) continue;
        if(!tabs && wm_modes[wm_space] && c->mode!=WM_TILED && !c->tab_hidden) continue;
        return navigate(p,q,swap);
    }
    return 0;
}

int wm_next_tab(void) { return step(1,0,1); }
int wm_step(int delta) { return step(delta,0,0); }

int wm_direction(int dx,int dy,int swap) {
    peer_t *p=primary(focus);
    if(!p || abs(dx)+abs(dy)!=1) return 0;
    int best=0;
    peer_t *target=NULL;
    for(int i=0;i<total;i++) {
        peer_t *q=order[i];
        if(q==p || q->conn->parent || !scene_visible(q)) continue;
        if(p->conn->mode==WM_TILED && q->conn->mode!=WM_TILED) continue;
        int x=2*(q->x-p->x)+(int)q->w-(int)p->w;
        int y=2*(q->y-p->y)+(int)q->h-(int)p->h;
        int along=dx*x+dy*y;
        if(along<=0) continue;
        int cost=along+abs(dx*y-dy*x)*3;
        if(!target || cost<best) { target=q; best=cost; }
    }
    if(!target && dx && wm_modes[wm_space]) return step(dx,swap,0);
    return navigate(p,target,swap);
}

/* A narrow physical gap with a taller, wider touch thumb at its centre.
 * During a grab only the guide moves. Commit once on release so a slow
 * client cannot exhaust its configure queue during a long finger drag. */
static int span(branch_t b) {
    return (b.vertical ? b.area.w:b.area.h)-tile_gap();
}

static int handle_at(int x,int y) {
    for(int i=0;i<handle_count;i++) {
        branch_t b=handles[i].branch;
        int along=b.vertical ? x-b.area.x:y-b.area.y;
        int across=b.vertical ? y-b.area.y:x-b.area.x;
        int length=b.vertical ? b.area.h:b.area.w;
        int center=b.at+tile_gap()/2;
        if(across>=0 && across<length && (abs(along-center)<tile_gap()/2 ||
           (abs(across-length/2)<dp(24) && abs(along-center)<touch_dp(20)))) return i;
    }
    return -1;
}

int wm_divider_hit(int x,int y) { return handle_at(x,y)>=0; }

void wm_divider_cancel(void) {
    if(dragging) redraw=1;
    dragging=0;
}

int wm_divider_drag(int x,int y,int down) {
    if(!dragging) {
        if(down<=0) return 0;
        int i=handle_at(x,y);
        if(i<0) return 0;
        moving=handles[i];
        preview=moving.branch.at;
        dragging=redraw=1;
        return 1;
    }
    branch_t b=moving.branch;
    int pos=(b.vertical ? x-b.area.x:y-b.area.y)-tile_gap()/2;
    preview=split_clamp(pos,b.lo,b.hi);
    redraw=1;
    if(down<0) {
        dragging=0;
        int ratio=split_clamp((preview*1000+span(b)/2)/span(b),100,900);
        if(moving.primary) wm_ratios[wm_space]=ratio;
        else shell_layout.nested[wm_space][moving.head][b.cut]=ratio;
        klog("P14_RATIO space=%d ratio=%d\n",wm_space+1,ratio);
        wm_reflow(focus);
        shell_save_layout();
    }
    return 1;
}

static void guide(graph_t *g,branch_t b,int at,word color,int thumb) {
    int length=b.vertical ? b.area.h:b.area.w;
    int center=at+tile_gap()/2,w=dp(thumb ? 1:3);
    int x=b.area.x,y=b.area.y;
    if(b.vertical) graph_fill_rect(g,x+center-w/2,y,w,length,color);
    else graph_fill_rect(g,x,y+center-w/2,length,w,color);
    if(!thumb) return;
    if(b.vertical) graph_fill_round(g,x+center-dp(2),y+length/2-dp(16),dp(4),dp(32),dp(2),theme_current()->muted);
    else graph_fill_round(g,x+length/2-dp(16),y+center-dp(2),dp(32),dp(4),dp(2),theme_current()->muted);
}

void wm_divider_paint(graph_t *g) {
    for(int i=0;i<handle_count;i++) {
        branch_t b=handles[i].branch;
        guide(g,b,b.at,theme_current()->border,1);
    }
    if(dragging) guide(g,moving.branch,preview,theme_current()->focus,0);
}
