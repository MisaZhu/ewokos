#include "xgpu.h"
#include <string.h>
#include <ewoksys/proc.h>
#include <ewoksys/kernel_tic.h>
#include "xmotion.h"
#include "xwin.h"

/* Presentation-only overlay, serialized by the xserver lock. Clients can
 * immediately resize, focus and present while their old pixels are moving. */
static struct {
    xwin_t* owner;
    uint32_t display;
    x_path_t path;
    graph_t* snapshot;
    graph_t* under;
    grect_t from, to, last, bounds;
    uint64_t start;
    unsigned frames;
    bool transferred;
} motion;

static unsigned run_id;

static xdock_tile_t tiles[X_DOCK_MAX];
static unsigned tile_count;
static uint32_t launcher_uuid;

void x_motion_tiles(x_t* x, int from_pid, proto_t* in) {
    xwin_t* dock = x->win_launcher;
    if(!dock || !in || dock->from_main_pid != proc_getpid(from_pid)) return;
    launcher_uuid = dock->from_main_pid_uuid;
    tile_count = 0;
    while(tile_count < X_DOCK_MAX &&
            proto_read_to(in, &tiles[tile_count], sizeof(xdock_tile_t)) == sizeof(xdock_tile_t))
        tile_count++;
}

static grect_t dock_target(x_t* x, xinfo_t* info, graph_t* g) {
    xwin_t* dock = x->win_launcher;
    if(dock && dock->from_main_pid_uuid == launcher_uuid && dock->xinfo &&
            dock->xinfo->visible && dock->xinfo->display_index == info->display_index) {
        grect_t d = dock->xinfo->wsr;
        for(unsigned i=0; i<tile_count; i++) {
            if(strncmp(tiles[i].command, info->name, X_APP_NAME_MAX)) continue;
            grect_t r = tiles[i].rect;
            if(r.x < 0 || r.y < 0 || r.w <= 0 || r.h <= 0 ||
                    (int64_t)r.x+r.w > d.w || (int64_t)r.y+r.h > d.h ||
                    d.x < 0 || d.y < 0 || (int64_t)d.x+d.w > g->w || (int64_t)d.y+d.h > g->h)
                break;
            r.x += d.x;
            r.y += d.y;
            return r;
        }
    }
    grect_t area = x_work_area(x, info->display_index);
    int size = g->w / 32 + 1;
    return (grect_t){(g->w-size)/2, area.y+area.h, size, size};
}

bool x_motion_owns(xwin_t* win) {
    return motion.owner && win == motion.owner;
}

/* Slide and motion share one 32 MiB budget. Only private scratch can be
 * recycled, never a canvas whose id has been published to another process.
 * A snapshot must match exactly. A backing store may be larger because all
 * reads and writes use explicit rects relative to motion.bounds. */
static graph_t* spare[2];

static void recycle(unsigned slot, graph_t* g) {
    if(!g) return;
    if(!spare[slot] && g->shm_id>0 && (int64_t)g->w*g->h<=4096*1024)
        spare[slot]=g;
    else graph_free(g);
}

void x_motion_trim(void) {
    for(unsigned i=0;i<2;i++) {
        if(spare[i]) graph_free(spare[i]);
        spare[i]=NULL;
    }
}

static graph_t* scratch(unsigned slot, int w, int h, bool exact) {
    graph_t* g=spare[slot];
    spare[slot]=NULL;
    if(g) {
        if((g->w==w && g->h==h) || (!exact && g->w>=w && g->h>=h)) return g;
        graph_free(g);
    }
    return x_scratch(w,h);
}

void x_motion_cancel(x_t* x) {
    if(!motion.owner) return;
    x_dirty(x, motion.display);
    uint64_t start=x_now_us();
    if(motion.transferred) graph_free(motion.snapshot);
    else recycle(1,motion.snapshot);
    recycle(0,motion.under);
    memset(&motion, 0, sizeof motion);
    x_phase(PH_RELEASE,start);
}

void x_motion_update(x_t* x, xwin_t* win, grect_t old, grect_t workspace, uint32_t state) {
    xinfo_t* info = win->xinfo;
    bool hidden = !info->visible;
    bool change = hidden != win->motion_hidden;
    win->motion_hidden = hidden;
    if(!change && (state == info->state || hidden)) return;
    if(win->off_space || !info->is_main || (info->style & (XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_RESIZE)) ||
            strcmp(x->config.theme.name, "misawm") || !win->frame_g ||
            !win->frame_g->buffer || !win->ready || info->display_index != x->current_display)
        return;
    graph_t* g = x_display_graph(x, info->display_index);
    grect_t target = info->winr;
    if(!g || old.w != win->frame_g->w || old.h != win->frame_g->h ||
            old.w > g->w+128 || old.h > g->h+128 ||
            target.w < 1 || target.h < 1 || target.w > g->w+128 || target.h > g->h+128 ||
            old.x < -g->w || old.y < -g->h || old.x > g->w || old.y > g->h ||
            target.x < -g->w || target.y < -g->h || target.x > g->w || target.y > g->h)
        return;

    uint64_t start=x_now_us();
    x_motion_cancel(x);
    /* The caller rebuilds on every frame size change. Keep the retiring
       decoration as the old picture instead of allocating and copying it.
       All work occurs under the compositor lock. The caller drops the WM
       mapping in the same batch as the old workspace before unlocking. */
    bool transfer=old.w!=target.w || old.h!=target.h;
    graph_t* src=NULL;
    int64_t dx=(int64_t)workspace.x-old.x, dy=(int64_t)workspace.y-old.y;
    /* Some themes and edge-to-edge windows only store a decoration ring.
     * Never sample a live blocking canvas in the middle of a paint. */
    if(state == XWIN_STATE_MAX || !x->config.xwm_theme.frameAlpha) {
        src=win_comp_src(win);
        if(!src || !src->buffer || dx < 0 || dy < 0 || dx >= old.w || dy >= old.h ||
                (!info->fps_async && info->painting && !info->update_requested))
            return;
    }
    if(change) {
        grect_t foot = dock_target(x, info, g);
        if(hidden) target = foot;
        else old = foot;
    }
    /* Every interpolated footprint lies inside this union. Keep one clean
       backing image across the run, refreshing only on actual scene damage. */
    grect_t bounds=old;
    rect_union_to(&bounds,&target);
    if(!rect_clip_to_graph(g,&bounds)) return;
    graph_t* under=scratch(0,bounds.w,bounds.h,false);
    if(!under) return;
    graph_t* snap=win->frame_g;
    if(!transfer) {
        snap=scratch(1,win->frame_g->w,win->frame_g->h,true);
        if(!snap) {
            graph_free(under);
            return;
        }
        x_blit(X_SAVE,win->frame_g,0,0,snap->w,snap->h,snap,0,0,snap->w,snap->h);
    }
    if(src) x_blit(X_SAVE,src,0,0,src->w,src->h,snap,dx,dy,src->w,src->h);
    if(transfer) win->frame_g=NULL;
    motion.transferred=transfer;
    run_id++;
    motion.bounds=bounds;
    motion.owner = win;
    motion.path = change ? X_MINIMIZE : X_ZOOM;
    motion.snapshot = snap;
    motion.under = under;
    motion.display = info->display_index;
    motion.from = old;
    motion.to = target;
    x_dirty(x, motion.display);
    x_phase(PH_SNAPSHOT,start);
}

void x_motion_tick(x_t* x, uint32_t display) {
    if(!motion.owner || motion.display != display) return;
    uint64_t age = kernel_tic_ms(NULL) - motion.start;
    if(x->current.win_drag || (motion.frames && (age > 750 ||
            (motion.frames >= 6 && age >= 320))))
        x_motion_cancel(x);
}

bool x_motion_erase(x_t* x, uint32_t display, grect_t* damage) {
    if(!motion.owner || motion.display != display || !motion.frames) return false;
    grect_t r = motion.last;
    if(!grect_insect(&motion.bounds,&r)) return false;
    x_blit(X_SAVE, motion.under,r.x-motion.bounds.x,r.y-motion.bounds.y,
            r.w,r.h,x->displays[display].g,r.x,r.y,r.w,r.h);
    *damage = r;
    return true;
}

bool x_motion_draw(x_t* x, uint32_t display, grect_t* damage, bool changed) {
    if(!motion.owner || motion.display != display) return false;
    graph_t* dst = x->displays[display].g;
    graph_t* src = motion.snapshot;
    uint64_t now = kernel_tic_ms(NULL);
    if(!motion.frames) motion.start = now;
    float t = (now-motion.start)/320.f;
    float limit = motion.frames < 6 ? (motion.frames+1)/7.f : 1;
    if(t > limit) t = limit;
    t = t*t*(3-2*t);
    grect_t a = motion.from, b = motion.to;
    grect_t r = {a.x+(b.x-a.x)*t, a.y+(b.y-a.y)*t,
                 a.w+(b.w-a.w)*t, a.h+(b.h-a.h)*t};
    if(!motion.frames || changed) {
        grect_t b=motion.bounds;
        x_blit(X_SAVE,dst,b.x,b.y,b.w,b.h,motion.under,0,0,b.w,b.h);
    }
    x->displays[display].frame_kind=motion.path==X_ZOOM ? FPS_ZOOM : FPS_MINIMIZE;
    x->displays[display].frame_run=run_id;
    x_stretch(motion.path, src, dst, r);
    *damage = motion.last = r;
    motion.frames++;
    x_repaint_req(x, display);
    return true;
}

/* Only the work area slides. Keep the menu, Dock and pointer stationary.
 * Restore the unshifted incoming scene before each compositor pass so
 * neither a backdrop capture nor a partial client update samples a slide. */
static struct {
    graph_t *outgoing, *incoming;
    grect_t area;
    uint64_t start;
    unsigned frames;
    uint32_t display;
    bool forward, reuse;
} slide;

bool x_transition_active(void) {
    return motion.owner || slide.outgoing;
}

void x_slide_cancel(x_t* x) {
    recycle(0,slide.outgoing);
    recycle(1,slide.incoming);
    if(slide.frames) x_dirty(x, slide.display);
    memset(&slide, 0, sizeof slide);
}

void x_slide_begin(x_t* x, bool forward) {
    x_slide_cancel(x);
    uint32_t display = x->current_display;
    graph_t* g = x_display_graph(x, display);
    if(!g) return;
    grect_t r = x_work_area(x, display);
    if(r.w < 2 || r.h < 2 || r.y < 0 || (int64_t)r.y+r.h > g->h ||
            (int64_t)r.w*r.h > 4096*2160) return;
    for(int i=0;i<2;i++) {
        if(spare[i] && (spare[i]->w!=r.w || spare[i]->h!=r.h)) {
            graph_free(spare[i]);
            spare[i]=NULL;
        }
    }
    slide.outgoing = spare[0] ? spare[0] : x_scratch(r.w, r.h);
    slide.incoming = spare[1] ? spare[1] : x_scratch(r.w, r.h);
    spare[0]=spare[1]=NULL;
    if(!slide.outgoing || !slide.outgoing->buffer ||
            !slide.incoming || !slide.incoming->buffer) {
        x_slide_cancel(x);
        return;
    }
    run_id++;
    slide.area = r;
    slide.forward = forward;
    slide.display = display;
    x_blit(X_SLIDE, g, 0, r.y, r.w, r.h, slide.outgoing, 0, 0, r.w, r.h);
    graph_t* saved = x->cursor.saved;
    if(saved)
        x_blit(X_SLIDE, saved, 0, 0, saved->w, saved->h, slide.outgoing,
                x->cursor.old_pos.x-x->cursor.offset.x,
                x->cursor.old_pos.y-x->cursor.offset.y-r.y, saved->w, saved->h);
}

void x_slide_erase(x_t* x, uint32_t display, bool changed) {
    if(!slide.incoming || display != slide.display) return;
    graph_t* g = x_display_graph(x, display);
    grect_t r = slide.area;
    if(!g || display != x->current_display || g->w != r.w || r.y+r.h > g->h ||
            x->current.win_drag || motion.owner) {
        x_slide_cancel(x);
        return;
    }
    slide.reuse=slide.frames && !changed;
    if(slide.frames && changed && !x->displays[display].dirty)
        x_blit(X_SLIDE, slide.incoming, 0, 0, r.w, r.h, g, 0, r.y, r.w, r.h);
}

bool x_slide_draw(x_t* x, uint32_t display, grect_t* damage) {
    if(!slide.outgoing || display != slide.display) return false;
    graph_t* g = x_display_graph(x, display);
    if(!g) {
        x_slide_cancel(x);
        return false;
    }
    grect_t r = slide.area;
    *damage = r;
    x->displays[display].frame_kind=FPS_SLIDE;
    x->displays[display].frame_run=run_id;
    uint64_t now = kernel_tic_ms(NULL);
    if(!slide.frames) slide.start = now;
    uint64_t age = now-slide.start;
    if((age >= 300 && slide.frames >= 6) || age > 700) {
        if(slide.reuse)
            x_blit(X_SLIDE,slide.incoming,0,0,r.w,r.h,g,0,r.y,r.w,r.h);
        slide.frames = 0;
        x_slide_cancel(x);
        return true;
    }
    float t = age/300.f;
    float limit = slide.frames < 6 ? (slide.frames+1)/7.f : 1;
    if(t > limit) t = limit;
    int enter = (int)(r.w*t*t*(3-2*t));
    int leave = r.w-enter;
    if(!slide.reuse)
        x_blit(X_SLIDE, g, 0, r.y, r.w, r.h, slide.incoming, 0, 0, r.w, r.h);
    if(leave > 0)
        x_blit(X_SLIDE, slide.outgoing, slide.forward ? enter : 0, 0, leave, r.h,
                g, slide.forward ? 0 : enter, r.y, leave, r.h);
    if(enter > 0)
        x_blit(X_SLIDE, slide.incoming, slide.forward ? 0 : leave, 0, enter, r.h,
                g, slide.forward ? leave : 0, r.y, enter, r.h);
    slide.frames++;
    x_repaint_req(x, display);
    return true;
}
