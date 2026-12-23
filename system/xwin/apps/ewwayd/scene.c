#include "lock.h"
#include "wm.h"
#include "touch.h"
#include <ewoksys/kernel_tic.h>
#include "shell.h"
#include <font/font.h>
#include <stdlib.h>

int desktop_w=640, desktop_h=440, redraw;
peer_t *focus;
damage_t scene_dirty;

/* Existing Shell invalidations use 1 for an unconditional repaint. Never
 * weaken one of these to a partial repaint when damage arrives later. */
void scene_damage(grect_t r) {
    if(!native_mode || redraw==1) { redraw=1; return; }
    damage_add(&scene_dirty,r,desktop_w,desktop_h);
    if(scene_dirty.full || scene_dirty.n) redraw=2;
}

void scene_damage_window(peer_t *p) {
    scene_damage((grect_t){p->x-12,p->y-TITLE-12,p->w+24,p->h+TITLE+28});
    popup_t *m=&p->conn->popup;
    if(m->pixels) scene_damage((grect_t){p->x+m->x,p->y+m->y,m->w,m->h});
}
static peer_t *grab, *last_bar;
static int click_x,click_y,dragged;
static grect_t drag_start;
static uint64_t click_time;
static int resizing, origin_x, origin_y, base_x, base_y;
static int mouse_x, mouse_y, desired_w, desired_h, decoration;
static font_t *font;

void scene_init(void) {
    x_theme_t theme={0};
    if(!shell_enabled()) x_get_theme(&theme);
    font=font_new(shell_enabled() ? "system":theme.fontName,true);
}
void scene_finish(void) {
    if(shell_enabled()) shell_finish();
    if(font) font_free(font);
}

static int clamp(int value,int lo,int hi) {
    return value<lo ? lo:value>hi ? hi:value;
}

/* Keep fitting windows entirely reachable. Oversized clients retain their
 * buffer geometry; decorations and hit testing use its visible intersection. */
void scene_constrain(peer_t *p) {
    if(p->conn->mode) {
        grect_t r=wm_bounds(p);
        p->x=r.x+clamp((r.w-(int)p->w)/2,0,r.w);
        p->y=r.y+clamp((r.h-(int)p->h)/2,0,r.h);
        return;
    }
    int right=desktop_w-(int)p->w;
    grect_t head=wm_output(wm_output_at(p->x+p->w/2));
    int bottom=head.h-(int)p->h;
    p->x=clamp(p->x,0,right>0 ? right:0);
    int top=shell_enabled() ? TITLE+44:TITLE;
    if(shell_enabled() && bottom-96>=top) bottom-=96;
    p->y=clamp(p->y,top,bottom>top ? bottom:top);
}

static int visible_width(peer_t *p) {
    grect_t r=wm_bounds(p);
    return clamp((p->conn->mode ? r.x+r.w:desktop_w)-p->x,0,p->w);
}

static int visible_height(peer_t *p) {
    grect_t r=wm_bounds(p);
    return clamp((p->conn->mode ? r.y+r.h:desktop_h)-p->y,0,p->h);
}

/* Conservative: only one proven XRGB cover is enough. Keep all snapshots
 * current so moving that cover can reveal a freshly committed image. */
int scene_occluded(peer_t *p) {
    if(!scene_visible(p)) return 1;
    if(wm_overview) { redraw=1; return 0; }
#ifndef EW_P5_FULL
    if(!native_mode || p==focus || p->conn->popup.pixels) return 0;
    grect_t r={p->x,p->y,visible_width(p),visible_height(p)};
    for(int i=wm_count-1;i>=0 && wm_stack[i]!=p;i--) {
        peer_t *top=wm_stack[i];
        if(!scene_visible(top) || !top->conn->opaque) continue;
        grect_t a=intersection(r,(grect_t){top->x,top->y,visible_width(top),visible_height(top)});
        if(a.w==r.w && a.h==r.h) return 1;
    }
#else
    (void)p;
#endif
    return 0;
}

void scene_map(peer_t *p) {
    if(shell_enabled()) {
        p->x=(desktop_w-(int)p->w)/2+(wm_count ? 118:-118);
        p->y=(desktop_h-(int)p->h)/2+wm_count*32-12;
    } else if(!wm_count) { p->x=40; p->y=56; }
    else if(wm_count==1) { p->x=240; p->y=160; }
    else { p->x=20+24*wm_count; p->y=40+24*wm_count; }
    wm_insert(p);
}

void desktop_cancel(void) {
    if(grab && resizing && grab->conn->pixels)
        configure(grab,desired_w,desired_h,0);
    grab=NULL;
    decoration=resizing=0;
}

void scene_unmap(peer_t *p) {
    connection_t *c=p->conn;
    if(!c->pixels) return;
    if(shell_enabled()) shell_window(p,0);
    free(c->pixels);
    c->pixels=NULL;
    if(grab==p) desktop_cancel();
    if(last_bar==p) last_bar=NULL;
    wm_remove(p);
    input_leave(p);
    p->w=p->h=p->press_serial=0;
    redraw=1;
}

/* Reverse region operation order resolves overlapping add/subtract without
 * exploding the number of rectangles. NULL input region means infinite. */
static int contains(const region_t *r,int x,int y) {
    if(!r->id) return 1;
    for(int i=(int)r->count-1;i>=0;i--) {
        int64_t dx=(int64_t)x-r->ops[i].x, dy=(int64_t)y-r->ops[i].y;
        if(dx>=0 && dx<r->ops[i].w && dy>=0 && dy<r->ops[i].h)
            return r->ops[i].add;
    }
    return 0;
}

enum { CONTENT, BAR, CLOSE, GRIP, MINIMIZE, MAXIMIZE, BLOCKED, EXIT_FULL };
static peer_t *locate(int x,int y,int *part) {
    *part=CONTENT;
    if(wm_overview) return NULL;
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *p=wm_stack[i];
        if(!scene_visible(p)) continue;
        if(popup_hit(p,x,y)) {
            if(wm_modal(p)!=p) *part=BLOCKED;
            return p;
        }
        if(p->conn->mode==WM_FULL) {
            grect_t r=wm_bounds(p);
            if(x<r.x || y<r.y || x>=r.x+r.w || y>=r.y+r.h) continue;
            if(wm_modal(p)!=p) { *part=BLOCKED; return p; }
            if(x<r.x+36 && y<r.y+32) { *part=EXIT_FULL; return p; }
            if(x<p->x || y<p->y || x>=p->x+(int)p->w || y>=p->y+(int)p->h) {
                *part=BLOCKED;
                return p;
            }
        }
        int u=x-p->x,v=y-p->y;
        int width=visible_width(p),height=visible_height(p);
        if(u<0 || u>=width || v < -TITLE || v>=height) continue;
        if(wm_modal(p)!=p) *part=BLOCKED;
        else if(p->conn->mode==WM_FULL) {
            if(v<0 || !contains(&p->conn->input_region,u,v)) *part=BLOCKED;
        } else if(v<0) {
            if(u>=width-TITLE) *part=CLOSE;
            else if(width>=112 && u>=width-2*TITLE) *part=MAXIMIZE;
            else if(width>=112 && u>=width-3*TITLE) *part=MINIMIZE;
            else *part=BAR;
        }
        else if(!p->conn->mode && u>=width-16 && v>=height-16 && width>=32 && height>=32)
            *part=GRIP;
        else if(!contains(&p->conn->input_region,u,v)) continue;
        return p;
    }
    return NULL;
}
peer_t *hit_test(int x,int y) {
    if(shell_enabled() && shell_overlay_hit(x,y)) return NULL;
    int part;
    peer_t *p=locate(x,y,&part);
    return part==CONTENT ? p:NULL;
}

/* Only drag handles need live pointer emulation. Toolbar keys, launchers
 * and destructive decoration buttons wait for a confirmed single tap. */
int touch_drag_target(int x,int y) {
    int part;
    if(shell_enabled() && shell_overlay_hit(x,y)) return 0;
    return locate(x,y,&part) && (part==BAR || part==GRIP);
}

void scene_interactive(peer_t *p,int resize) {
    if(!scene_visible(p) || wm_modal(p)!=p || p->conn->mode==WM_FULL) return;
    drag_start=p->conn->mode ? p->conn->normal:(grect_t){p->x,p->y,p->w,p->h};
    dragged=0;
    grab=p;
    resizing=resize;
    origin_x=mouse_x; origin_y=mouse_y;
    base_x=resize ? visible_width(p):p->x;
    base_y=resize ? visible_height(p):p->y;
    desired_w=p->w; desired_h=p->h;
    decoration=1;
}

int desktop_mouse(int x,int y,int down) {
    mouse_x=x; mouse_y=y;
    if(down>0 && popup_click(x,y)) {
        /* Swallow the entire dismissal gesture, including motion/up. */
        desktop_cancel();
        decoration=1;
        return 1;
    }
    if(!decoration && wm_overview) {
        if(down>0) { wm_pick(x,y); decoration=1; }
        return down!=0;
    }
    if(shell_enabled() && !decoration && (shell_overlay_hit(x,y) || !wm_full_at(x,y)) && shell_mouse(x,y,down)) return 1;
    if(down>0 && !decoration) {
        int part;
        peer_t *p=locate(x,y,&part);
        set_focus(p);
        if(!p || part==CONTENT) return 0;
        decoration=1;
        if(part==CLOSE) queue(p,p->id[TOP],1,NULL,0);
        else if(part==MINIMIZE) scene_state(p,13);
        else if(part==EXIT_FULL) scene_state(p,12);
        else if(part==MAXIMIZE) scene_state(p,p->conn->mode ? 10:9);
        else if(part==GRIP) scene_interactive(p,1);
        else if(part==BAR) {
            uint64_t now=kernel_tic_ms(0);
            if(last_bar==p && now-click_time<=420 && abs(x-click_x)<=6 && abs(y-click_y)<=6) {
                last_bar=NULL;
                scene_state(p,p->conn->mode ? 10:9);
            } else {
                last_bar=p; click_time=now; click_x=x; click_y=y;
                scene_interactive(p,0);
            }
        }
    }
    if(!decoration) return 0;
    if(grab) {
        int a=base_x+x-origin_x,b=base_y+y-origin_y;
        if(resizing) {
            connection_t *c=grab->conn;
            a=clamp(a,c->min_w ? c->min_w:1,c->max_w ? c->max_w:MAX_SIDE);
            b=clamp(b,c->min_h ? c->min_h:1,c->max_h ? c->max_h:MAX_SIDE);
            if(b>MAX_POOL/4/a) b=MAX_POOL/4/a;
            if(a!=desired_w || b!=desired_h) {
                desired_w=a; desired_h=b;
                configure(grab,a,b,1);
            }
        } else if(dragged || abs(x-origin_x)>3 || abs(y-origin_y)>3) {
            if(!dragged && grab->conn->mode) {
                peer_t *p=grab;
                int dx=grab->conn->normal.w/2;
                grect_t saved=drag_start;
                wm_layout(p,WM_NORMAL,-1);
                scene_interactive(p,0);
                drag_start=saved;
                base_x=a=x-dx;
                base_y=b=y+TITLE/2;
            }
            dragged=1;
            last_bar=NULL;
            scene_damage_window(grab);
            grab->x=a; grab->y=b;
            scene_constrain(grab);
            scene_damage_window(grab);
        }
    }
    if(down<0) {
        if(grab && dragged && !resizing) {
            int head=wm_output_at(x);
            grect_t r=wm_output(head);
            int mode=y<=r.y+8 ? WM_MAX:x<=r.x+8 ? WM_LEFT:x>=r.x+r.w-9 ? WM_RIGHT:WM_NORMAL;
            if(mode) {
                peer_t *p=grab;
                wm_layout(p,mode,head);
                if(drag_start.w) p->conn->normal=drag_start;
            }
        }
        desktop_cancel();
    }
    return 1;
}

static word over(word src,word dst) {
    unsigned inv=255-(src>>24);
    if(!inv) return src;
    word out=0xff000000;
    for(int shift=0;shift<24;shift+=8) {
        unsigned value=((src>>shift)&255)+(((dst>>shift)&255)*inv+127)/255;
        out|=(value>255 ? 255:value)<<shift;
    }
    return out;
}

void scene_clip(graph_t *g,grect_t r) {
    if(!r.w || !r.h) return;
    grect_t old=g->clip;
    g->clip=r;
    if(lock_active()) { lock_paint(g); g->clip=old; return; }
    int start=0,covered=0;
#ifndef EW_P5_FULL
    /* A fully opaque surface covering this entire damaged rectangle
     * makes the background and every lower layer irrelevant. */
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *p=wm_stack[i];
        if(!scene_visible(p) || !p->conn->opaque) continue;
        grect_t a=intersection(r,(grect_t){p->x,p->y,visible_width(p),visible_height(p)});
        if(a.w==r.w && a.h==r.h) { start=i; covered=1; break; }
    }
#endif
    if(!covered) {
        if(shell_enabled()) {
            if(r.w==g->w && r.h==g->h) shell_background(g);
            else shell_restore(g,r);
        } else graph_fill_rect(g,r.x,r.y,r.w,r.h,0xff162435);
    }
    int full=0;
    for(int i=0;i<wm_count;i++) if(scene_visible(wm_stack[i]) && wm_stack[i]->conn->mode==WM_FULL) full=1;
    if(shell_enabled() && full) shell_paint(g);
    for(int i=start;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        if(!scene_visible(p)) continue;
        int fullscreen=p->conn->mode==WM_FULL;
        if(fullscreen) {
            grect_t area=wm_bounds(p);
            graph_fill_rect(g,area.x,area.y,area.w,area.h,0xff000000);
        }
        int width=visible_width(p),height=visible_height(p);
        int x=p->x,y=p->y,right=x+width,bottom=y+height;
        if(!intersection(r,(grect_t){x-12,y-TITLE-12,width+24,height+TITLE+28}).w) {
            popup_paint(p,g);
            continue;
        }
        if(!fullscreen && (!covered || i!=start)) {
            if(shell_enabled()) {
                for(int j=12;j>0;j-=3)
                    graph_fill_round(g,x-j,y-TITLE-j+4,width+j*2,height+TITLE+j*2,10,0x1608101f);
                graph_fill_rect(g,x,y-TITLE,width,TITLE,p==focus ? 0xff243552:0xff48556b);
                if(width>=TITLE) graph_fill_circle(g,right-12,y-12,8,0xffd45757);
            } else graph_fill_rect(g,x,y-TITLE,width,TITLE,p==focus ? 0xff186a94:0xff364c61);
            if(font && width>=80) {
                char text[64];
                unsigned n=(width-(width>=112 ? 84:36))/14;
                if(n>=sizeof(text)) n=sizeof(text)-1;
                strncpy(text,p->conn->title[0] ? p->conn->title:"Wayland",n);
                text[n]=0;
                graph_draw_text_font(g,x+8,y-20,text,font,14,0xfff5f9ff);
            }
            if(width>=112) {
                graph_line(g,right-65,y-9,right-55,y-9,0xffffffff);
                graph_rect(g,right-41,y-17,10,10,0xffffffff);
                if(p->conn->mode) graph_rect(g,right-38,y-20,10,10,0xffffffff);
            }
            if(width>=TITLE) {
                graph_line(g,right-16,y-16,right-8,y-8,0xffffffff);
                graph_line(g,right-16,y-8,right-8,y-16,0xffffffff);
            }
        }
        grect_t a=intersection(r,(grect_t){x,y,width,height});
        for(int row=a.y;row<a.y+a.h;row++) {
            word *dst=g->buffer+row*g->w+a.x;
            word *src=p->conn->pixels+(row-y)*p->w+(a.x-x);
            if(p->conn->opaque) memcpy(dst,src,a.w*4);
            else for(int col=0;col<a.w;col++) dst[col]=over(src[col],dst[col]);
        }
        if(fullscreen) {
            grect_t area=wm_bounds(p);
            graph_fill_round(g,area.x+4,area.y+4,28,24,5,0xff243552);
            graph_rect(g,area.x+11,area.y+12,11,10,0xffffffff);
            graph_rect(g,area.x+15,area.y+9,11,10,0xffffffff);
        }
        if(!p->conn->mode && width>=32 && height>=32)
            for(int j=4;j<14;j+=4)
                graph_line(g,right-j,bottom-2,right-2,bottom-j,0xffffffff);
        popup_paint(p,g);
    }
    if(shell_enabled() && !full) shell_paint(g);
    if(shell_enabled()) shell_overlay_paint(g);
    if(wm_overview) shell_overview(g);
    peer_t *icon=drag_image();
    if(icon && icon->conn->sprite) {
        int x=icon->x+icon->conn->off_x,y=icon->y+icon->conn->off_y;
        grect_t a=intersection(r,(grect_t){x,y,icon->w,icon->h});
        for(int j=a.y;j<a.y+a.h;j++) for(int i=a.x;i<a.x+a.w;i++) {
            word src=icon->conn->sprite[(j-y)*icon->w+i-x];
            word *dst=g->buffer+j*g->w+i;
            *dst=over(src,*dst);
        }
    }
    g->clip=old;
}

void scene_paint(xwin_t *w,graph_t *g) {
    scene_clip(g,(grect_t){0,0,g->w,g->h});
}
