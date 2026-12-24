#include "lock.h"
#include "capture.h"
#include "blend.h"
#include "wm.h"
#include "touch.h"
#include <ewoksys/kernel_tic.h>
#include "shell.h"
#include "chrome.h"
#include "panel.h"
#include <font/font.h>
#include <stdlib.h>
#include <stdio.h>
#include "shell-icons.h"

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
    scene_damage((grect_t){p->x-12,p->y-title_height()-12,p->w+24,p->h+title_height()+28});
    popup_t *m=&p->conn->popup;
    if(m->pixels) scene_damage((grect_t){p->x+m->x,p->y+m->y,m->w,m->h});
}
static peer_t *grab, *last_bar;
static int click_x,click_y,dragged;
static grect_t drag_start,edge_preview;
static uint64_t click_time;
static int resizing, origin_x, origin_y, base_x, base_y;
static int mouse_x, mouse_y, desired_w, desired_h, decoration;
static font_t *font;

void scene_init(void) {
    x_theme_t theme={0};
    if(!shell_enabled()) x_get_theme(&theme);
    if(!shell_enabled()) font=font_new(theme.fontName,true);
}
void scene_finish(void) {
    capture_cancel();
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
    int inset=p17_enabled() && right>=2*dp(2) ? dp(2):0;
    p->x=clamp(p->x,inset,right>0 ? right-inset:0);
    int top=shell_enabled() ? title_height()+top_margin():title_height();
    if(shell_enabled() && bottom-dock_margin()>=top) bottom-=dock_margin();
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
    peer_t *layers[CLIENTS];
    wm_layers(layers);
    for(int i=wm_count-1;i>=0 && layers[i]!=p;i--) {
        peer_t *top=layers[i];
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
    wm_divider_cancel();
    if(edge_preview.w) { edge_preview=(grect_t){0}; redraw=1; }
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
    chrome_touch(0,0,0);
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

enum { CONTENT, BAR, CLOSE, GRIP, MINIMIZE, MAXIMIZE, BLOCKED, EXIT_FULL, NEXT_TAB };
static int three_controls(int width) {
    return width>=(dpi_active() ? 3*title_height()+dp(48):112);
}

static int grip_size(void) { return dpi_active() ? touch_dp(24):16; }

static peer_t *locate(int x,int y,int *part) {
    *part=CONTENT;
    if(wm_overview) return NULL;
    peer_t *layers[CLIENTS];
    wm_layers(layers);
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *p=layers[i];
        if(!scene_visible(p)) continue;
        if(popup_hit(p,x,y)) {
            if(wm_modal(p)!=p) *part=BLOCKED;
            return p;
        }
        if(p->conn->mode==WM_FULL) {
            grect_t r=wm_bounds(p);
            if(x<r.x || y<r.y || x>=r.x+r.w || y>=r.y+r.h) continue;
            if(wm_modal(p)!=p) { *part=BLOCKED; return p; }
            if(x<r.x+(dpi_active() ? dp(44):36) && y<r.y+(dpi_active() ? dp(44):32)) { *part=EXIT_FULL; return p; }
            if(x<p->x || y<p->y || x>=p->x+(int)p->w || y>=p->y+(int)p->h) {
                *part=BLOCKED;
                return p;
            }
        }
        int u=x-p->x,v=y-p->y;
        int width=visible_width(p),height=visible_height(p);
        if(u<0 || u>=width || v < -(p->conn->mode==WM_TILED ? tile_title_height():title_height()) || v>=height) continue;
        if(wm_modal(p)!=p) *part=BLOCKED;
        else if(p->conn->mode==WM_FULL) {
            if(v<0 || !contains(&p->conn->input_region,u,v)) *part=BLOCKED;
        } else if(v<0) {
            if(u>=width-title_height()) *part=CLOSE;
            else if(three_controls(width) && u>=width-2*title_height()) *part=MAXIMIZE;
            else if(three_controls(width) && u>=width-3*title_height()) *part=MINIMIZE;
            else if(p->conn->mode==WM_TILED && p->conn->tab_count>1 && u<title_height()+dp(12))
                *part=NEXT_TAB;
            else *part=BAR;
        }
        else if(!p->conn->mode && u>=width-grip_size() && v>=height-grip_size() && width>=dp(32) && height>=dp(32))
            *part=GRIP;
        else if(!contains(&p->conn->input_region,u,v)) continue;
        return p;
    }
    return NULL;
}
peer_t *p17_hit_title(int x,int y) {
    int part;
    peer_t *p=locate(x,y,&part);
    return part==BAR ? p:NULL;
}

/* A held finger may highlight a control. Activation still requires a
 * confirmed single tap, and feedback never changes focus or input state. */
static peer_t *highlight;
static int highlighted;
void chrome_touch(int x,int y,int active) {
    if(!dpi_active()) return;
    int part=CONTENT;
    peer_t *p=active ? locate(x,y,&part):NULL;
    if(part!=CLOSE && part!=MINIMIZE && part!=MAXIMIZE) p=NULL;
    if(p==highlight && (!p || part==highlighted)) return;
    if(highlight) scene_damage_window(highlight);
    highlight=p;
    highlighted=part;
    if(p) scene_damage_window(p);
}

/* Frame colour and padding can change without changing configure size
 * or moving the touch targets. The focus rule stays inside the title. */
static void title_frame(graph_t *g,peer_t *p,int width,int height,int shadow_height) {
    const ew_theme_t *t=theme_current();
    int x=p->x,y=p->y-height;
    unsigned fill=p==focus ? t->accent:t->surface;
    if(t->id==EW_DEFAULT && t->accent==0xff2462be)
        fill=p==focus ? 0xff243552:0xff48556b;
    if(t->shadow) for(int j=12;j>0;j-=3)
        graph_fill_round(g,x-j,y-j+4,width+j*2,shadow_height+j*2,t->radius,
                         ((t->shadow/3)<<24)|0x08101f);
    graph_fill_rect(g,x,y,width,height,fill);
    if(t->id!=EW_DEFAULT || t->focus!=0xff1d58ac)
        graph_fill_rect(g,x,y+height-dp(2),width,dp(2),p==focus ? t->focus:t->border);
}

static word title_ink(peer_t *p) {
    const ew_theme_t *t=theme_current();
    if(t->id==EW_DEFAULT && t->accent==0xff2462be) return 0xfff5f9ff;
    return p==focus ? t->on_accent:t->ink;
}

/* Draw outside the client extent. In particular a titleless tile keeps
 * the same focus indication and no text or input target is obscured. */
static void frame_edge(graph_t *g,peer_t *p,int width,int height,int title) {
    const ew_theme_t *t=theme_current();
    int line=dp(p==focus ? 2:1);
    word color=p==focus ? t->focus:t->border;
    int x=p->x-line,y=p->y-title-line;
    graph_fill_rect(g,x,y,width+2*line,line,color);
    graph_fill_rect(g,x,p->y+height,width+2*line,line,color);
    graph_fill_rect(g,x,y+line,line,height+title,color);
    graph_fill_rect(g,p->x+width,y+line,line,height+title,color);
}

static void paint_title(graph_t *g,peer_t *p,int width) {
    int h=title_height(),x=p->x,y=p->y-h,right=x+width;
    const ew_theme_t *t=theme_current();
    if(p17_enabled()) {
        graph_fill_rect(g,x,y,width,h,t->surface);
        graph_fill_rect(g,x,y+h-dp(1),width,dp(1),t->border);
    } else title_frame(g,p,width,h,h);
    int pad=4+t->gap;
    int count=three_controls(width) ? 3:width>=h;
    int room=width-count*h-dp(pad*2);
    if(p->conn->mode==WM_TILED && p->conn->tab_count>1) {
        char label[32];
        snprintf(label,sizeof(label),"%d/%d",p->conn->tab_index+1,p->conn->tab_count);
        graph_fill_round(g,x+dp(3),y+dp(3),h+dp(6),h-dp(6),dp(6),t->accent);
        shell_heading(g,ui_logical(x)+6,ui_logical(y+(h-sp(14))/2)-2,
                      ui_logical(h),label,14,t->on_accent);
        x+=h+dp(12);
        room-=h+dp(12);
    }
    if(p17_enabled() && room>dp(88) && p->conn->app>0 && p->conn->app<=EW_APP_COUNT) {
        int side=dp(22);
        shell_glyph(g,(grect_t){x+dp(pad),y+(h-side)/2,side,side},p->conn->app);
        x+=dp(30);
        room-=dp(30);
    }
    word ink=p17_enabled() ? (p==focus ? t->ink:t->muted):title_ink(p);
    if(room>=dp(16)) {
        const char *s=p->conn->title[0] ? p->conn->title:"Wayland";
        shell_heading(g,ui_logical(x)+pad,ui_logical(y+(h-sp(16))/2)-2,
                      ui_logical(room),s,16,ink);
    }
    for(int i=0;i<count;i++) {
        int cx=right-h*i-h/2,cy=y+h/2;
        int part=i==0 ? CLOSE:i==1 ? MAXIMIZE:MINIMIZE;
        int pressed=highlight==p && highlighted==part;
        if(pressed) graph_fill_round(g,cx-dp(14),cy-dp(14),dp(28),dp(28),dp(6),i ? t->accent:0xffae343d);
        word glyph=pressed ? (i ? t->on_accent:0xffffffff):ink;
        int line=dp(1)+1,r=dp(7);
        if(part==MINIMIZE) graph_fill_rect(g,cx-r,cy+dp(5),2*r,line,glyph);
        else if(part==MAXIMIZE) {
            int d=p->conn->mode && p->conn->mode!=WM_TILED ? dp(4):0;
            for(int j=0;j<line;j++) {
                int side=2*r-2*j-d;
                graph_rect(g,cx-r+j,cy-r+j+d,side,side,glyph);
                if(d) graph_rect(g,cx-r+j+d,cy-r+j,side,side,glyph);
            }
        } else {
            r=dp(6);
            for(int j=-line/2;j<line-line/2;j++) {
                graph_line(g,cx-r,cy-r+j,cx+r,cy+r+j,glyph);
                graph_line(g,cx-r,cy+r+j,cx+r,cy-r+j,glyph);
            }
        }
    }
}

static int divider(int x,int y) {
    if(wm_overview || !wm_modes[wm_space] || !wm_divider_hit(x,y)) return 0;
    int part;
    peer_t *p=locate(x,y,&part);
    return !p || (p->conn->mode==WM_TILED && part==CONTENT && !popup_hit(p,x,y));
}

peer_t *hit_test(int x,int y) {
    if((shell_enabled() && shell_overlay_hit(x,y)) || divider(x,y)) return NULL;
    int part;
    peer_t *p=locate(x,y,&part);
    return part==CONTENT ? p:NULL;
}

/* Only drag handles need live pointer emulation. Toolbar keys, launchers
 * and destructive decoration buttons wait for a confirmed single tap. */
int touch_drag_target(int x,int y) {
    int part;
    if(shell_enabled() && shell_overlay_hit(x,y)) return 0;
    return divider(x,y) || (locate(x,y,&part) && (part==BAR || part==GRIP));
}

void scene_interactive(peer_t *p,int resize) {
    if(!scene_visible(p) || wm_modal(p)!=p || p->conn->mode==WM_FULL) return;
    if(resize && p->conn->mode==WM_TILED) return;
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
        /* Release the top-bar press that entered Overview. Otherwise
         * its stale shell capture swallows the next window action. */
        if(down<0 && shell_enabled()) shell_mouse(x,y,down);
        if(down>0) { wm_pick(x,y); decoration=1; }
        return down!=0;
    }
    if(shell_enabled() && !decoration && (shell_overlay_hit(x,y) || !wm_full_at(x,y)) && shell_mouse(x,y,down)) return 1;
    if(!grab && ((down>0 && !decoration && divider(x,y)) || (down<=0 && decoration))
       && wm_divider_drag(x,y,down)) {
        decoration=down>=0;
        return 1;
    }
    if(down>0 && !decoration) {
        int part;
        peer_t *p=locate(x,y,&part);
        set_focus(p);
        if(!p || part==CONTENT) return 0;
        decoration=1;
        if(part==CLOSE) {
            if(!queue(p,p->id[TOP],1,NULL,0)) shell_closing(p);
        }
        else if(part==NEXT_TAB) wm_next_tab();
        else if(part==MINIMIZE) scene_state(p,13);
        else if(part==EXIT_FULL) scene_state(p,12);
        else if(part==MAXIMIZE) scene_state(p,p->conn->mode && p->conn->mode!=WM_TILED ? 10:9);
        else if(part==GRIP) scene_interactive(p,1);
        else if(part==BAR) {
            uint64_t now=kernel_tic_ms(0);
            if(last_bar==p && now-click_time<=420 && abs(x-click_x)<=touch_dp(6) && abs(y-click_y)<=touch_dp(6)) {
                last_bar=NULL;
                scene_state(p,p->conn->mode && p->conn->mode!=WM_TILED ? 10:9);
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
            wm_limit_float(grab,&a,&b);
            if(b>MAX_POOL/4/a) b=MAX_POOL/4/a;
            if(a!=desired_w || b!=desired_h) {
                desired_w=a; desired_h=b;
                configure(grab,a,b,1);
            }
        } else if(dragged || abs(x-origin_x)>touch_dp(3) || abs(y-origin_y)>touch_dp(3)) {
            if(!dragged && grab->conn->mode) {
                peer_t *p=grab;
                int dx=grab->conn->normal.w/2;
                grect_t saved=drag_start;
                if(p->conn->mode==WM_TILED) wm_detach(p);
                else wm_layout(p,WM_NORMAL,-1);
                scene_interactive(p,0);
                drag_start=saved;
                base_x=a=x-dx;
                base_y=b=y+title_height()/2;
            }
            dragged=1;
            last_bar=NULL;
            scene_damage_window(grab);
            grab->x=a; grab->y=b;
            scene_constrain(grab);
            scene_damage_window(grab);
            grect_t head=wm_output(wm_output_at(x));
            int edge=touch_dp(8),left=x<=head.x+edge,right=x>=head.x+head.w-edge-1;
            if(edge_preview.w) { edge_preview=(grect_t){0}; redraw=1; }
            if(y<=head.y+edge || left || right) {
                edge_preview=head;
                edge_preview.y+=top_margin();
                edge_preview.h-=top_margin()+(head.y+head.h==desktop_h ? dock_margin():0);
                if(y<=head.y+edge) edge_preview=framed_bounds(edge_preview);
                else if(!wm_snap_pair(grab,wm_output_at(x),left ? WM_LEFT:WM_RIGHT,&edge_preview)) {
                    if(left) edge_preview.w/=2;
                    else { edge_preview.x+=head.w/2; edge_preview.w-=head.w/2; }
                    edge_preview=framed_bounds(edge_preview);
                }
                if(p17_enabled()) klog("P17_SNAP preview=%d x=%d w=%d\n",
                    y<=head.y+edge ? WM_MAX:left ? WM_LEFT:WM_RIGHT,edge_preview.x,edge_preview.w);
                redraw=1;
            }
        }
    }
    if(down<0) {
        if(grab && dragged && !resizing) {
            int head=wm_output_at(x);
            grect_t r=wm_output(head);
            int edge=touch_dp(8);
            int mode=y<=r.y+edge ? WM_MAX:x<=r.x+edge ? WM_LEFT:x>=r.x+r.w-edge-1 ? WM_RIGHT:WM_NORMAL;
            if(mode) {
                peer_t *p=grab;
                if(!wm_snap_pair(p,head,mode,NULL)) wm_layout(p,mode,head);
                if(p17_enabled()) klog("P17_SNAP commit=%d\n",mode);
                if(drag_start.w) p->conn->normal=drag_start;
            }
        }
        desktop_cancel();
    }
    return 1;
}

#include "capture.inc"

void scene_clip(graph_t *g,grect_t r) {
    if(!r.w || !r.h) return;
    grect_t old=g->clip;
    g->clip=r;
    if(lock_active()) { lock_paint(g); g->clip=old; return; }
    peer_t *layers[CLIENTS];
    wm_layers(layers);
    int start=0,covered=0;
    grect_t hole={0};
#ifndef EW_P5_FULL
    /* A fully opaque surface covering this entire damaged rectangle
     * makes the background and every lower layer irrelevant. */
    for(int i=wm_count-1;i>=0;i--) {
        peer_t *p=layers[i];
        if(!scene_visible(p) || !p->conn->opaque) continue;
        grect_t a=intersection(r,(grect_t){p->x,p->y,visible_width(p),visible_height(p)});
        if(a.w==r.w && a.h==r.h) { start=i; covered=1; break; }
        if(a.w*a.h>hole.w*hole.h) hole=a;
    }
#endif
    if(!covered) {
        if(shell_enabled()) {
            /* Even a tiled window that misses the bar or Dock can hide
             * most wallpaper reads. Leave small regions on the fast path. */
            if(hole.w*hole.h>=65536) {
                grect_t strips[4];
                unsigned n=background_strips(r,hole,strips);
                for(unsigned j=0;j<n;j++) shell_restore(g,strips[j]);
            } else if(r.w==g->w && r.h==g->h) shell_background(g);
            else shell_restore(g,r);
        } else graph_fill_rect(g,r.x,r.y,r.w,r.h,0xff162435);
    }
    int full=0;
    for(int i=0;i<wm_count;i++) if(scene_visible(layers[i]) && layers[i]->conn->mode==WM_FULL) full=1;
    if(shell_enabled() && full) shell_paint(g);
    int guides=0;
    for(int i=start;i<wm_count;i++) {
        peer_t *p=layers[i];
        if(!scene_visible(p)) continue;
        if(!guides && !full && (p->conn->mode!=WM_TILED || p->conn->popup.pixels)) { wm_divider_paint(g); guides=1; }
        int fullscreen=p->conn->mode==WM_FULL;
        if(fullscreen) {
            grect_t area=wm_bounds(p);
            graph_fill_rect(g,area.x,area.y,area.w,area.h,0xff000000);
        }
        int width=visible_width(p),height=visible_height(p);
        int x=p->x,y=p->y,right=x+width,bottom=y+height;
        if(!intersection(r,(grect_t){x-12,y-title_height()-12,width+24,height+title_height()+28}).w) {
            popup_paint(p,g);
            continue;
        }
        int decorated=!fullscreen && (!covered || i!=start) &&
                      (p->conn->mode!=WM_TILED || !p17_titles_hidden());
        if(!fullscreen && p17_enabled() && (!covered || i!=start))
            frame_edge(g,p,width,height,decorated ? title_height():0);
        if(decorated && dpi_active()) {
            paint_title(g,p,width);
        } else if(decorated) {
            if(shell_enabled()) {
                title_frame(g,p,width,TITLE,height+TITLE);
                if(width>=TITLE) graph_fill_circle(g,right-12,y-12,8,0xffd45757);
            } else graph_fill_rect(g,x,y-TITLE,width,TITLE,p==focus ? 0xff186a94:0xff364c61);
            if(shell_enabled() && width>=80) {
                shell_heading(g,x+8,y-20,width-(width>=112 ? 84:36),
                              p->conn->title[0] ? p->conn->title:"Wayland",14,title_ink(p));
            } else if(font && width>=80) {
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
            else blend_row(dst,src,a.w);
        }
        if(fullscreen) {
            grect_t area=wm_bounds(p);
            graph_fill_round(g,area.x+dp(4),area.y+dp(4),dp(dpi_active()?36:28),dp(dpi_active()?36:24),dp(5),0xff243552);
            graph_rect(g,area.x+dp(11),area.y+dp(12),dp(11),dp(10),0xffffffff);
            graph_rect(g,area.x+dp(15),area.y+dp(9),dp(11),dp(10),0xffffffff);
        }
        if(!p->conn->mode && width>=dp(32) && height>=dp(32))
            for(int j=4;j<14;j+=4)
                graph_line(g,right-dp(j),bottom-dp(2),right-dp(2),bottom-dp(j),0xffffffff);
        popup_paint(p,g);
    }
    if(!guides && !full) wm_divider_paint(g);
    if(edge_preview.w) {
        grect_t a=edge_preview;
        for(int j=0;j<dp(4);j++)
            graph_rect(g,a.x+j,a.y+j,a.w-2*j,a.h-2*j,theme_current()->focus);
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
    if(capture_active()) capture_paint(g,r);
    g->clip=old;
}

void scene_paint(xwin_t *w,graph_t *g) {
    scene_clip(g,(grect_t){0,0,g->w,g->h});
}
