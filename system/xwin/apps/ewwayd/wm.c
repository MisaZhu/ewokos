#include "lock.h"
#include "wm.h"
#include "shell.h"
#include "chrome.h"
#include "native.h"

peer_t *wm_stack[CLIENTS];
int wm_count,wm_space,wm_overview;
static int output[CLIENTS];

/* Never persist an untrusted title or use it as a key. Only a registered
 * application with one independent primary window may claim a remembered
 * place. Positions are local to this desktop session and workspace. */
typedef struct {
    unsigned app;
    char id[80];
    int x,y;
} place_t;
static place_t places[WM_SPACES][CLIENTS];
static unsigned next_place[WM_SPACES];

static void position(peer_t *p,int save) {
    connection_t *c=p->conn;
    if(c->parent || !c->app || !c->app_id[0]) return;
    for(int i=0;i<wm_count;i++) {
        connection_t *other=wm_stack[i]->conn;
        if(c!=other && !other->parent && c->app==other->app &&
           !strcmp(c->app_id,other->app_id)) return;
    }
    place_t *table=places[c->workspace], *slot=NULL;
    for(int i=0;i<CLIENTS;i++)
        if(c->app==table[i].app && !strcmp(c->app_id,table[i].id)) { slot=&table[i]; break; }
    if(save) {
        if(!slot) slot=&table[next_place[c->workspace]++%CLIENTS];
        slot->app=c->app;
        memcpy(slot->id,c->app_id,sizeof(slot->id));
        slot->x=c->mode ? c->normal.x:p->x;
        slot->y=c->mode ? c->normal.y:p->y;
    } else if(slot) {
        p->x=slot->x;
        p->y=slot->y;
    }
}

grect_t wm_output(int i) {
#ifndef EWWAYD_LEGACY
    grect_t r;
    if(native_mode && !native_output(i,&r.x,&r.y,&r.w,&r.h)) return r;
#else
    (void)i;
#endif
    return (grect_t){0,0,desktop_w,desktop_h};
}

int wm_output_at(int x) {
#ifndef EWWAYD_LEGACY
    for(int i=0;i<native_count();i++) {
        grect_t r=wm_output(i);
        if(x<r.x+r.w) return i;
    }
#else
    (void)x;
#endif
    return 0;
}

grect_t wm_bounds(peer_t *p) {
    int mode=p->conn->mode;
    if(mode==WM_TILED) return p->conn->tile;
    grect_t r=wm_output(output[p->conn-clients]);
    if(mode==WM_FULL) return r;
    if(mode==WM_LEFT || mode==WM_RIGHT) {
        int half=r.w/2;
        if(mode==WM_RIGHT) { r.x+=half; r.w-=half; }
        else r.w=half;
    }
    r=framed_bounds(r);
    int top=title_height()+(shell_enabled() ? top_margin():0);
    r.h-=top+(shell_enabled() && r.y+r.h==desktop_h ? dock_margin():0);
    r.y+=top;
    if(r.h<1) r.h=1;
    if(r.w<1) r.w=1;
    return r;
}

/* Send a bounded configure for an oversized floating window. Never lie
 * about a client's committed size or override its xdg minimum. */
void wm_limit_float(peer_t *p,int *width,int *height) {
    if(!p17_enabled() || p->conn->mode!=WM_NORMAL) return;
    grect_t r=framed_bounds(wm_output(wm_output_at(p->x+p->w/2)));
    int h=r.h-top_margin()-title_height()-(r.y+r.h==desktop_h ? dock_margin():0);
    if(*width>r.w && r.w>=p->conn->min_w) *width=r.w;
    if(h>0 && *height>h && h>=p->conn->min_h) *height=h;
}

void wm_fit_float(peer_t *p) {
    if(!p->conn->pixels) return;
    int w=p->w,h=p->h;
    wm_limit_float(p,&w,&h);
    if(w!=(int)p->w || h!=(int)p->h) configure(p,w,h,0);
}

/* Client sizes change only on a successful buffer commit. During a
 * transition the compositor clips the previous snapshot to this tile. */
void wm_layout(peer_t *p,int mode,int head) {
    connection_t *c=p->conn;
    if(!c->mode && mode && c->pixels)
        c->normal=(grect_t){p->x,p->y,p->w,p->h};
    if(mode==WM_FULL && c->mode!=WM_FULL) c->previous=c->mode;
    if(head>=0) output[c-clients]=head;
    c->mode=mode;
    grect_t r=mode ? wm_bounds(p):c->normal;
    if(!mode && !r.w) r=(grect_t){40,title_height()+top_margin(),desktop_w/2,desktop_h/2};
    if(c->max_w && r.w>c->max_w) r.w=c->max_w;
    if(c->max_h && r.h>c->max_h) r.h=c->max_h;
    if(r.w<c->min_w) r.w=c->min_w;
    if(r.h<c->min_h) r.h=c->min_h;
    wm_limit_float(p,&r.w,&r.h);
    if(r.w>MAX_SIDE) r.w=MAX_SIDE;
    if(r.h>MAX_SIDE) r.h=MAX_SIDE;
    if(r.w>MAX_POOL/4/r.h) r.h=MAX_POOL/4/r.w;
    if(c->pixels) {
        desktop_cancel();
        if(mode) scene_constrain(p);
        /* The committed buffer may still fill the old tile. Constrain
         * floating placement after the client commits its restored size. */
        else { p->x=r.x; p->y=r.y; }
    }
    configure(p,r.w,r.h,0);
    redraw=1;
}

static peer_t *root(peer_t *p) {
    while(p->conn->parent) p=p->conn->parent;
    return p;
}

int scene_visible(peer_t *p) {
    for(;p;p=p->conn->parent)
        if(!p->conn->pixels || p->conn->minimized || p->conn->tab_hidden || p->conn->workspace!=wm_space) return 0;
    return 1;
}

/* wm_stack records activation order for workspace focus, cycling and Dock.
 * Raising a tile must not bury the floating controls that overlap it.
 * Keep transients above tile contents, and preserve normal MRU semantics
 * when a maximized or fullscreen surface takes over the output. */
void wm_layers(peer_t **layers) {
    int tiled=0;
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if(p->conn->mode==WM_TILED && !p->conn->popup.pixels) layers[tiled++]=p;
        if((p->conn->mode==WM_MAX || p->conn->mode==WM_FULL) && scene_visible(p)) {
            memcpy(layers,wm_stack,wm_count*sizeof(*layers));
            return;
        }
    }
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if(p->conn->mode!=WM_TILED || p->conn->popup.pixels) layers[tiled++]=p;
    }
}

/* A dialog blocks only its own parent tree, never unrelated applications. */
peer_t *wm_modal(peer_t *p) {
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *q=wm_stack[i];
        if(!q->conn->modal || !q->conn->parent || !scene_visible(q)) continue;
        if(root(q)!=root(p)) continue;
        for(peer_t *a=p;a;a=a->conn->parent) if(a==q) return p;
        return q;
    }
    return p;
}

static peer_t *front(void) {
    for(int i=wm_count-1;i>=0;i--)
        if(scene_visible(wm_stack[i])) return wm_stack[i];
    return NULL;
}

static void raise_one(peer_t *p) {
    for(int i=0;i<wm_count;i++) if(wm_stack[i]==p) {
        memmove(wm_stack+i,wm_stack+i+1,(wm_count-i-1)*sizeof(*wm_stack));
        wm_stack[wm_count-1]=p;
        break;
    }
}

static void raise_family(peer_t *p) {
    peer_t *order[CLIENTS];
    int n=0;
    peer_t *r=root(p);
    for(int i=0;i<wm_count;i++) if(root(wm_stack[i])==r)
        order[n++]=wm_stack[i];
    /* Keep descendants above their parent even after late set_parent. */
    for(int pass=0;n && pass<CLIENTS;pass++)
        for(int i=0;i<n;i++) if(order[i]) {
            peer_t *q=order[i];
            if(q->conn->parent) {
                int j=0;
                while(j<n && order[j]!=q->conn->parent) j++;
                if(j<n) continue;
            }
            raise_one(q);
            order[i]=NULL;
        }
    if(p!=r) {
        raise_one(p);
        for(int i=0;i<wm_count;i++) order[i]=wm_stack[i];
        for(int i=0;i<wm_count;i++)
            for(peer_t *a=order[i]->conn->parent;a;a=a->conn->parent)
                if(a==p) { raise_one(order[i]); break; }
    }
}

static void hide_inputs(void) {
    desktop_cancel();
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if(scene_visible(p) && !wm_overview) continue;
        if(p->conn->popup.pixels) {
            queue(p,p->id[POP_ROLE],1,NULL,0);
            popup_clear(p);
        }
        input_leave(p);
    }
    redraw=1;
}

void set_focus(peer_t *p) {
    if(p && lock_active()) return;
    if(p) {
        if(!p->conn->pixels) return;
        wm_overview=0;
        int reflow=root(p)->conn->tab_hidden || p->conn->workspace!=wm_space;
        if(p->conn->workspace!=wm_space) {
            wm_space=p->conn->workspace;
            hide_inputs();
        }
        for(peer_t *a=p;a;a=a->conn->parent) {
            reflow|=a->conn->minimized;
            a->conn->minimized=0;
        }
        if(reflow) wm_reflow(p);
        p=wm_modal(p);
        if(!scene_visible(p)) return;
        raise_family(p);
    }
    if(focus==p) return;
    peer_t *old=focus;
    focus=p;
    if(old && old->conn->pixels) configure(old,0,0,0);
    if(p) configure(p,0,0,0);
    selection_focus(old,p);
    input_focus(old,p);
    redraw=1;
}

void scene_parent(peer_t *p) {
    connection_t *c=p->conn;
    if(!c->pixels) return;
    if(c->parent) c->workspace=c->parent->conn->workspace;
    wm_reflow(p);
    if(scene_visible(p)) set_focus(p);
    else {
        hide_inputs();
        if(focus && !scene_visible(focus)) set_focus(front());
    }
    redraw=1;
}

void scene_state(peer_t *p,int op) {
    connection_t *c=p->conn;
    int head=c->head ? c->head-1:wm_output_at(p->x+p->w/2);
    c->head=0;
    if(op==13) {
        c->minimized=1;
        if(!c->pixels) return;
        wm_reflow(NULL);
        hide_inputs();
        if(focus && !scene_visible(focus)) set_focus(front());
        return;
    }
    if(op==11) wm_layout(p,WM_FULL,head);
    else if(op==12 && c->mode==WM_FULL) wm_layout(p,c->previous,-1);
    else if(op==9 || op==10) {
        int mode=op==9 ? WM_MAX:WM_NORMAL;
        if(c->mode==WM_FULL) { c->previous=mode; configure(p,0,0,0); }
        else if(c->mode!=mode) wm_layout(p,mode,head);
        else configure(p,0,0,0);
    } else configure(p,0,0,0);
    if(c->pixels && !c->mode && wm_modes[wm_space]) {
        /* Rejoining a tile must not save the old maximized buffer as
         * the new floating geometry while configure is in flight. */
        grect_t saved=c->normal;
        wm_reflow(p);
        if(c->mode==WM_TILED && saved.w) c->normal=saved;
    }
    if(op==9 || op==10) klog("P14_MAX app=%u active=%d\n",c->app,c->mode==WM_MAX);
}

void wm_insert(peer_t *p) {
    connection_t *c=p->conn;
    c->workspace=c->parent ? c->parent->conn->workspace:wm_space;
    if(c->parent) {
        peer_t *a=c->parent;
        int siblings=0;
        for(int i=0;i<wm_count;i++) if(wm_stack[i]->conn->parent==a) siblings++;
        p->x=a->x+((int)a->w-(int)p->w)/2+siblings*36;
        p->y=a->y+((int)a->h-(int)p->h)/2+siblings*32;
    } else {
        int assigned=c->app && shell_enabled() ? shell_default_space(c->app):-1;
        if(assigned>=0 && assigned<wm_spaces && assigned!=wm_space && !lock_active()) {
            wm_switch(assigned,0);
            c->workspace=assigned;
        }
        position(p,0);
    }
    scene_constrain(p);
    wm_stack[wm_count++]=p;
    if(shell_enabled()) shell_window(p,1);
    wm_track(p,1);
    if(wm_modes[wm_space]) wm_reflow(p);
    if(scene_visible(p)) set_focus(p);
    wm_fit_float(p);
    redraw=1;
}

void wm_remove(peer_t *p) {
    lock_forget(p);
    connection_t *c=p->conn;
    position(p,1);
    for(int i=0;i<wm_count;i++) {
        connection_t *q=wm_stack[i]->conn;
        if(q->parent==p) { q->parent=c->parent; q->modal=0; }
    }
    for(int i=0;i<wm_count;i++) if(wm_stack[i]==p) {
        memmove(wm_stack+i,wm_stack+i+1,(wm_count-i-1)*sizeof(*wm_stack));
        wm_count--;
        break;
    }
    wm_track(p,0);
    if(wm_modes[wm_space]) wm_reflow(focus==p ? NULL:focus);
    if(focus==p || (focus && !scene_visible(focus))) set_focus(front());
    c->mode=c->minimized=c->previous=0;
    c->normal=(grect_t){0};
}

void shell_cycle(void) {
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if((scene_visible(p) || (p->conn->workspace==wm_space && p->conn->tab_hidden && !p->conn->minimized)) && wm_modal(p)!=focus) {
            set_focus(p);
            klog("SHELL_SWITCH\n");
            return;
        }
    }
}

void wm_switch(int space,int move) {
    if(space<0 || space>=WM_SPACES || lock_active()) return;
    if(space>=wm_spaces && !wm_set_spaces(space+1)) return;
    peer_t *moved=move ? focus:NULL;
    if(moved) {
        peer_t *r=root(focus);
        position(r,1);
        for(int i=0;i<wm_count;i++)
            if(root(wm_stack[i])==r) wm_stack[i]->conn->workspace=space;
    }
    wm_space=space;
    wm_overview=0;
    /* The remembered column index can shift if a background client
     * closes while this workspace is hidden. Reveal its last active
     * window before selecting the new visible front. */
    wm_reflow(moved ? moved:front());
    hide_inputs();
    set_focus(moved ? moved:front());
    klog("P14_SPACE space=%d move=%d\n",space+1,!!moved);
}

void wm_toggle(void) {
    wm_overview=!wm_overview;
    hide_inputs();
    set_focus(wm_overview ? NULL:front());
}

int wm_key(unsigned code,unsigned mods) {
    if(code==24 && (mods&8)) { wm_toggle(); return 1; }
    if((mods&8) && code>=2 && code<=11) { wm_switch(code-2,mods&1); return 1; }
    if(wm_overview) {
        if(code==1) wm_toggle();
        return 1;
    }
    if((mods&8) && code==38) return wm_set_mode((wm_modes[wm_space]+1)%4);
    if(!focus) return 0;
    int mode=focus->conn->mode;
    if(code==87) { scene_state(focus,mode==WM_FULL ? 12:11); return 1; }
    if(!(mods&8)) return 0;
    if(code==20) wm_float_toggle();
    else if(code==26 || code==27) wm_step(code==26 ? -1:1);
    else if(code==35 || code==36 || code==37 || code==39)
        wm_direction((code==39)-(code==35),(code==36)-(code==37),mods&1);
    else if(code==67) scene_state(focus,13);
    else if(code==68) scene_state(focus,mode && mode!=WM_TILED ? 10:9);
    else if(code==105 || code==106) {
        if(wm_modes[wm_space]) wm_direction(code==105 ? -1:1,0,mods&1);
        else wm_layout(focus,code==105 ? WM_LEFT:WM_RIGHT,wm_output_at(focus->x+focus->w/2));
    } else if((code==103 || code==108) && wm_modes[wm_space])
        wm_direction(0,code==103 ? -1:1,mods&1);
    else return 0;
    return 1;
}

grect_t wm_card(int i) {
    int cols=1;
    while(cols*cols<wm_count) cols++;
    int rows=wm_count ? (wm_count+cols-1)/cols:1;
    int w=(ui_width()-96)/cols, h=(ui_height()-160)/rows;
    if(w>520) w=520;
    if(h>340) h=340;
    return (grect_t){(ui_width()-cols*w)/2+i%cols*w+6,(ui_height()-rows*h)/2+i/cols*h+6,w-12,h-12};
}

int wm_pick(int x,int y) {
    x=ui_logical(x); y=ui_logical(y);
    if(shell_pick_space(x,y)) return 1;
    for(int i=0;i<wm_count;i++) {
        grect_t r=wm_card(i);
        if(x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h) {
            set_focus(wm_stack[i]);
            return 1;
        }
    }
    wm_toggle();
    return 1;
}

int wm_full_at(int x,int y) {
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *p=wm_stack[i];
        if(p->conn->mode!=WM_FULL || !scene_visible(p)) continue;
        grect_t r=wm_bounds(p);
        if(x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h) return 1;
    }
    return 0;
}
