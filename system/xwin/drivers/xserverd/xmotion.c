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
    graph_t* snapshot;
    graph_t* under;
    grect_t from, to, last;
    uint64_t start;
    unsigned frames;
} motion;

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

void x_motion_cancel(x_t* x) {
    if(!motion.owner) return;
    x_dirty(x, motion.display);
    graph_free(motion.snapshot);
    graph_free(motion.under);
    memset(&motion, 0, sizeof motion);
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

    x_motion_cancel(x);
    graph_t* snap = graph_dup(win->frame_g);
    if(!snap) return;
    /* Some themes and edge-to-edge windows only store a decoration ring.
     * Never sample a live blocking canvas in the middle of a paint. */
    if(state == XWIN_STATE_MAX || !x->config.xwm_theme.frameAlpha) {
        graph_t* src = win_comp_src(win);
        int64_t dx = (int64_t)workspace.x-old.x, dy = (int64_t)workspace.y-old.y;
        if(!src || !src->buffer || dx < 0 || dy < 0 || dx >= old.w || dy >= old.h ||
                (!info->fps_async && info->painting && !info->update_requested)) {
            graph_free(snap);
            return;
        }
        graph_blt(src,0,0,src->w,src->h,snap,dx,dy,src->w,src->h);
    }
    if(change) {
        grect_t foot = dock_target(x, info, g);
        if(hidden) target = foot;
        else old = foot;
    }
    int w = old.w > target.w ? old.w : target.w;
    int h = old.h > target.h ? old.h : target.h;
    graph_t* under = graph_new(NULL, w, h);
    if(!under || !under->buffer) {
        graph_free(snap);
        graph_free(under);
        return;
    }
    motion.owner = win;
    motion.snapshot = snap;
    motion.under = under;
    motion.display = info->display_index;
    motion.from = old;
    motion.to = target;
    x_dirty(x, motion.display);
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
    graph_blt(motion.under,0,0,r.w,r.h,x->displays[display].g,r.x,r.y,r.w,r.h);
    *damage = r;
    return true;
}

bool x_motion_draw(x_t* x, uint32_t display, grect_t* damage) {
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
    graph_blt(dst,r.x,r.y,r.w,r.h,motion.under,0,0,r.w,r.h);
    /* A clipped nearest-neighbour stretch. No per-frame allocations or
     * canvas IPC, and the next pass only erases the previous footprint. */
    int left = r.x < 0 ? -r.x : 0;
    int right = r.x+r.w > dst->w ? dst->w-r.x : r.w;
    uint64_t step = ((uint64_t)src->w<<16)/r.w;
    for(int y = r.y < 0 ? -r.y : 0; y < r.h && r.y+y < dst->h; y++) {
        uint32_t* row = src->buffer + (y*src->h/r.h)*src->w;
        uint32_t* out = dst->buffer + (r.y+y)*dst->w;
        uint64_t u = left*step;
        for(int i=left; i<right; i++,u+=step) {
            uint32_t c = row[u>>16];
            unsigned alpha = c>>24;
            if(alpha == 255) out[r.x+i] = c;
            else if(alpha) {
                uint32_t bg = out[r.x+i];
                uint32_t rb = ((c&0xff00ff)*alpha+(bg&0xff00ff)*(256-alpha))>>8;
                uint32_t green = ((c&0xff00)*alpha+(bg&0xff00)*(256-alpha))>>8;
                out[r.x+i] = 0xff000000 | (rb&0xff00ff) | (green&0xff00);
            }
        }
    }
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
    bool forward;
} slide;

void x_slide_cancel(x_t* x) {
    if(slide.outgoing) graph_free(slide.outgoing);
    if(slide.incoming) graph_free(slide.incoming);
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
    slide.outgoing = graph_new(NULL, r.w, r.h);
    slide.incoming = graph_new(NULL, r.w, r.h);
    if(!slide.outgoing || !slide.outgoing->buffer ||
            !slide.incoming || !slide.incoming->buffer) {
        x_slide_cancel(x);
        return;
    }
    slide.area = r;
    slide.forward = forward;
    slide.display = display;
    graph_blt(g, 0, r.y, r.w, r.h, slide.outgoing, 0, 0, r.w, r.h);
    graph_t* saved = x->cursor.saved;
    if(saved)
        graph_blt(saved, 0, 0, saved->w, saved->h, slide.outgoing,
                x->cursor.old_pos.x-x->cursor.offset.x,
                x->cursor.old_pos.y-x->cursor.offset.y-r.y, saved->w, saved->h);
}

void x_slide_erase(x_t* x, uint32_t display) {
    if(!slide.incoming || display != slide.display) return;
    graph_t* g = x_display_graph(x, display);
    grect_t r = slide.area;
    if(!g || display != x->current_display || g->w != r.w || r.y+r.h > g->h ||
            x->current.win_drag || motion.owner) {
        x_slide_cancel(x);
        return;
    }
    if(slide.frames)
        graph_blt(slide.incoming, 0, 0, r.w, r.h, g, 0, r.y, r.w, r.h);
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
    uint64_t now = kernel_tic_ms(NULL);
    if(!slide.frames) slide.start = now;
    uint64_t age = now-slide.start;
    if((age >= 300 && slide.frames >= 6) || age > 700) {
        /* The incoming desktop has already been restored. */
        slide.frames = 0;
        x_slide_cancel(x);
        return true;
    }
    float t = age/300.f;
    float limit = slide.frames < 6 ? (slide.frames+1)/7.f : 1;
    if(t > limit) t = limit;
    int enter = (int)(r.w*t*t*(3-2*t));
    int leave = r.w-enter;
    graph_blt(g, 0, r.y, r.w, r.h, slide.incoming, 0, 0, r.w, r.h);
    if(leave > 0)
        graph_blt(slide.outgoing, slide.forward ? enter : 0, 0, leave, r.h,
                g, slide.forward ? 0 : enter, r.y, leave, r.h);
    if(enter > 0)
        graph_blt(slide.incoming, slide.forward ? 0 : leave, 0, enter, r.h,
                g, slide.forward ? leave : 0, r.y, enter, r.h);
    slide.frames++;
    x_repaint_req(x, display);
    return true;
}
