/*compositing: desktop drawing, per-window content preparation and the
  blits that put window pictures onto the display graph*/
#include <string.h>
#include <ewoksys/ipc.h>
#include <ewoksys/syscall.h> //IPC_ERROR_RETRY
#include <x/xwm.h>
#include "xrender.h"
#include "xwin.h"
#include "xinput.h" //FRAME_R_* pressed-region ids

static bool top_proc(x_t* x, xwin_t* win) {
    if(x->win_focus == NULL)
        return false;
    if(win->from_main_pid == x->win_focus->from_main_pid)
        return true;
    return false;
}

/*a frosted frame needs the real backdrop: xserverd keeps a clean per-window
  snapshot of everything below the window and hands it to xwm instead of the
  display, which under a placed window only carries that window's own glass*/
static bool win_backdrop_active(x_t* x, xwin_t* win) {
    return x->config.xwm_theme.frameBlur != 0 && frame_cuts_ws(x, win);
}

/*the theme's ws_blur frosts the client area and lays the published buffer
  back over it inside frame_g - but xwm only does that for a translucent
  (alpha) window; an opaque one covers the glass completely, so xwm leaves
  its frame_g workspace untouched. Routing an opaque window through the
  frame_g path would then composite a workspace nobody ever filled (a
  frameless/maximized opaque window has no other reason to copy its content
  into frame_g), and it would pay a DRAW_FRAME IPC on every present for
  nothing. So ws_blur only steers the compositor for alpha windows.*/
static bool ws_blur_active(x_t* x, xwin_t* win) {
    /*must mirror MisaWM::drawFrame's gate: a window carrying
      XWIN_STYLE_NO_WS_EFFECT never gets its published buffer blended into
      frame_g, so the compositor must not source its client area from
      frame_g either - otherwise the content is dropped and the window goes
      invisible (e.g. an alpha XWIN_STYLE_SPRITE window).

      While the breaker holds xwm down the glass blend cannot run (it lives
      in xwm's DRAW_FRAME), so the compositor sources the published buffer
      directly instead of compositing a stale ring: fresh content without
      the frost, exactly the degradation a dead xwm gives.*/
    return x->config.xwm_theme.wsBlur != 0 &&
            win->xinfo != NULL && win->xinfo->alpha &&
            (win->xinfo->style & XWIN_STYLE_NO_WS_EFFECT) == 0 &&
            x->xwm_down_ms == 0;
}

/*whether the compositor should maintain a clean per-window backdrop snapshot.
  Three independent reasons:
  - the theme wants a frosted frame, so xwm needs the pristine pixels below
    the window as the DRAW_FRAME source (win_backdrop_active);
  - the window is an edge-to-edge alpha one (a fullscreen launcher, say):
    its whole content is translucent and updates in place, so restoring the
    snapshot before each re-blend lets the compositor avoid escalating every
    present into a whole-display rebuild (desktop IPC + every window's frame
    IPC + full recomposite + full flush);
  - the theme blurs the client area of a translucent window (ws_blur): xwm
    needs the pristine pixels below it for the same reason, and an edge-to-edge
    one is not the only case - any alpha window under ws_blur visits xwm on
    every present.
  The snapshot is window-private; draw_win hands it to xwm whenever it exists
  (see prepare_win_content), because the display under a placed translucent
  window carries that window's own glass.*/
static bool win_keeps_backdrop(x_t* x, xwin_t* win) {
    if(win_backdrop_active(x, win))
        return true;
    if(win->xinfo != NULL && win->xinfo->alpha)
        return true;
    return false;
}

/*copy rect (display coords) of the current display into the window-local
  backdrop. Only call while the display in rect holds exactly what is below
  win: right after something below repainted it, or during a bottom-to-top
  rebuild before win itself is composited.*/
static void capture_backdrop(x_t* x, xwin_t* win, const grect_t* rect) {
    if(!win_keeps_backdrop(x, win))
        return;
    x_display_t* display = &x->displays[win->xinfo->display_index];
    if(display->g == NULL)
        return;

    int32_t ww = win->xinfo->winr.w;
    int32_t wh = win->xinfo->winr.h;
    if(win->backdrop == NULL || win->backdrop->w != ww || win->backdrop->h != wh) {
        win->backdrop_valid = false;
        if(win->backdrop != NULL)
            x_free_canvas(x, win->backdrop);
        win->backdrop = graph_new_shm(ww, wh);
        if(win->backdrop == NULL)
            return;
        graph_clear(win->backdrop, 0);
    }

    grect_t d = *rect;
    grect_t bounds = {win->xinfo->winr.x, win->xinfo->winr.y, ww, wh};
    if(!grect_insect(&bounds, &d) || !rect_clip_to_graph(display->g, &d) ||
            d.w <= 0 || d.h <= 0)
        return;
    grect_t visible = bounds;
    if(!rect_clip_to_graph(display->g, &visible))
        return;
    bool matching = win->backdrop_valid &&
            memcmp(&win->backdrop_rect, &bounds, sizeof(bounds)) == 0 &&
            memcmp(&win->backdrop_visible, &visible, sizeof(visible)) == 0;
    if(!matching && !rect_contains(&d, &visible)) {
        win->backdrop_valid = false;
        return; //a partial capture cannot initialize a complete snapshot
    }
    graph_blt(display->g, d.x, d.y, d.w, d.h,
            win->backdrop, d.x - win->xinfo->winr.x, d.y - win->xinfo->winr.y,
            d.w, d.h);
    win->backdrop_rect = bounds;
    win->backdrop_visible = visible;
    win->backdrop_valid = true;
    if(++win->backdrop_generation == 0)
        ++win->backdrop_generation;
    win->frame_dirty = true;
    win->frame_full = true;
}

static void win_mark_frame_dirty(x_t* x, xwin_t* win) {
    x_display_t *display = &x->displays[win->xinfo->display_index];

    /*a client rewrites the shared title in place and only asks for a plain
      repaint, so a title change arrives as content-only damage. The title is
      part of the decoration ring, which corners_only deliberately keeps as-is,
      so a changed title must force a full redraw here or the title bar freezes
      on the old text. last_title mirrors what the ring currently holds; the
      compare is a 32-byte scan, far cheaper than the redraw it gates.*/
    if(strncmp(win->last_title, win->xinfo->title, XWIN_TITLE_MAX) != 0) {
        strncpy(win->last_title, win->xinfo->title, XWIN_TITLE_MAX - 1);
        win->last_title[XWIN_TITLE_MAX - 1] = '\0';
        win->frame_dirty = true;
        win->frame_full = true; //title is decoration: redraw the whole ring
    }

    /*the background effect mixes the desktop into the frame of an unfocused
      window, so its frame has to be built again whenever the content
      changed. Without such an effect the frame keeps its picture.*/
    if(win->dirty && win_bg_effect_active(x, win)) {
        win->frame_dirty = true;
        win->frame_full = true; //the blend covers the whole frame
        return;
    }

    /*a desktop repaint only invalidates the frames that blend with what is
      below them; a frame drawn opaquely still holds a valid picture*/
    if(display->dirty && need_repaint_frame(x, win)) {
        win->frame_dirty = true;
        win->frame_full = true; //what is below changed: the frost is stale
    }
}

/*the workspace area gets fully overwritten by the blt in
  prepare_win_content, so only the decoration ring around it has to be
  reset for the alpha drawing of xwm*/
static void clear_frame_ring(xwin_t* win) {
    graph_t* g = win->frame_g;
    if(g == NULL)
        return;

    grect_t bounds = {0, 0, g->w, g->h};
    grect_t ws = {win->xinfo->wsr.x - win->xinfo->winr.x,
            win->xinfo->wsr.y - win->xinfo->winr.y,
            win->xinfo->wsr.w, win->xinfo->wsr.h};

    if(!grect_insect(&bounds, &ws) ||
            (ws.x == 0 && ws.y == 0 && ws.w == g->w && ws.h == g->h)) {
        graph_clear(g, 0);
        return;
    }

    graph_set(g, 0, 0, g->w, ws.y, 0); //top
    graph_set(g, 0, ws.y + ws.h, g->w, g->h - ws.y - ws.h, 0); //bottom
    graph_set(g, 0, ws.y, ws.x, ws.h, 0); //left
    graph_set(g, ws.x + ws.w, ws.y, g->w - ws.x - ws.w, ws.h, 0); //right
}

static void prepare_win_content(x_t* x, xwin_t* win, bool backdrop_stable,
        const grect_t* band) {
    x_display_t *display = &x->displays[win->xinfo->display_index];
    if(display->g == NULL)
        return;

    if(win->frame_g == NULL)
        return;

    /*corners_only: nothing the decoration depends on changed (frame_full clear,
      the backdrop below is stable, no ws blur or bg effect to rebuild) - only
      this window's own workspace content did. The ring already in frame_g is
      still valid, so it is NOT cleared and the xwm only re-cuts the rounded
      corners the fresh workspace blit below overwrites. Gated on the WM's
      retained-decoration capability and a rounded theme (round > 0) - the same
      glass model that honours content_only, with or without blur; WMs that
      redraw their ring every frame never receive it.*/
    bool corners_only = win->frame_dirty && !win->frame_full && backdrop_stable &&
            x->xwm_retained_decorations &&
            x->config.xwm_theme.round > 0 &&
            !ws_blur_active(x, win) && !win_bg_effect_active(x, win);

    bool content_only = x->xwm_retained_decorations &&
            win->frame_dirty && !win->frame_full && backdrop_stable &&
            win->xinfo->alpha && !win_bg_effect_active(x, win);
    /*while the breaker holds a LIVE xwm down, keep the last good decoration
      ring: no DRAW_FRAME will repaint it, and clearing it would flash every
      window undecorated. A dead xwm keeps the old behaviour (cleared ring,
      decoration-less composite).*/
    bool keep_ring = x->xwm_down_ms != 0 && check_xwm(x);
    if(win->frame_dirty && !corners_only && !content_only && !keep_ring)
        clear_frame_ring(win);

    /*two kinds of windows need their content inside frame_g:
      - the background effect mixes the desktop into the whole window, so
        the blended picture has to be rebuilt there on every change;
      - a translucent frame (rounded corners) is drawn on top of the
        workspace, so xwm has to blend it over a fresh content copy.
      Every other workspace is composited straight from the client's own
      published buffer in draw_win, so this copy stays untouched.*/
    if((win_bg_effect_active(x, win) || frame_cuts_ws(x, win)) &&
            (win->dirty || win->frame_dirty)) {
        graph_t* g = win_comp_src(win);
        if(g != NULL) {
            int32_t ox = win->xinfo->wsr.x - win->xinfo->winr.x;
            int32_t oy = win->xinfo->wsr.y - win->xinfo->winr.y;
            /*with a damage band only that part of the workspace changed, so
              only that part has to be refreshed inside frame_g (the rest
              still holds the previous content the glass was blended over)*/
            grect_t cp = {0, 0, (int32_t)win->xinfo->wsr.w, (int32_t)win->xinfo->wsr.h};
            if(band != NULL) {
                cp = *band;
                cp.x -= ox;
                cp.y -= oy;
                grect_t ws_bounds = {0, 0, (int32_t)win->xinfo->wsr.w, (int32_t)win->xinfo->wsr.h};
                if(!grect_insect(&ws_bounds, &cp))
                    cp.w = cp.h = 0;
            }
            if(cp.w > 0 && cp.h > 0)
                graph_blt(g, cp.x, cp.y, cp.w, cp.h,
                        win->frame_g, ox + cp.x, oy + cp.y, cp.w, cp.h);
        }
    }

    if(!win->frame_dirty && !ws_blur_active(x, win))
        return;

    /*a decoration-less window (no frame AND no title) only visits xwm for the
      background effect; without it there is nothing to draw, so the DRAW_FRAME
      round trip is skipped. A fullscreen window is decoration-less too (it
      carries NO_FRAME|NO_TITLE), so it gets the same treatment; a plain
      maximized window keeps its title band and buttons and is NOT skipped.*/
    if(win_decoration_less(win) &&
            !win_bg_effect_active(x, win) && !ws_blur_active(x, win))
        return;

    if(!xwm_usable(x))
        return;

    proto_t in;
    graph_t* src = display->g;
    /*the display under a placed window carries that window's own glass, so
      whenever a clean backdrop snapshot exists it is the source xwm has to
      read - not only for a frosted frame. An in-place alpha present (the
      win_alpha_inplace_ok path) leaves display->g holding exactly the
      previous blend of this window, and a theme that blurs the client area
      (ws_blur) would then blur its own last output: the frost feeds itself
      and smears and darkens a little more on every present, which is the
      flicker a fullscreen launcher shows while its selection moves.*/
    if(win->backdrop != NULL && win->backdrop_valid &&
            (win_backdrop_active(x, win) || win->xinfo->alpha))
        src = win->backdrop; //window-local clean backdrop, not the display
    /*the backdrop handed over is byte-identical to the previous DRAW_FRAME's
      only when it is the window-local snapshot and it was not recaptured this
      frame; a full-display src is never claimed stable*/
    bool backdrop_unchanged = backdrop_stable && (src == win->backdrop);
    PF->format(&in, "i,i,i,m",
        src == display->g ? display->g_shm_id : src->shm_id,
        src->w,
        src->h,
        win->xinfo, sizeof(xinfo_t));

    if(top_proc(x, win))
        PF->addi(&in, 1); //top win
    else
        PF->addi(&in, 0);
    PF->addi(&in, backdrop_unchanged ? 1 : 0);
    PF->addi(&in, corners_only ? 1 : 0);
    xwm_frame_meta_t meta = {
        win->backdrop_generation, src == win->backdrop, content_only,
        {0, 0, 0, 0}, 0, XWM_PRESS_NONE
    };
    switch(win->frame_pressed) {
        case FRAME_R_TITLE+1: meta.pressed = XWM_PRESS_TITLE; break;
        case FRAME_R_CLOSE+1: meta.pressed = XWM_PRESS_CLOSE; break;
        case FRAME_R_MIN+1:   meta.pressed = XWM_PRESS_MIN;   break;
        case FRAME_R_MAX+1:   meta.pressed = XWM_PRESS_MAX;   break;
        default: break;
    }
    if(band != NULL && content_only) {
        meta.damage = *band;
        meta.damage_valid = 1;
    }
    PF->add(&in, &meta, sizeof(meta));

    /*bounded: a wedged xwm must not park the compositor (and with it input
      and every client). Hand-over and reply are polled separately so the
      request id survives a budget expiry: the draw stays in flight and
      draw_win collects it before the next composite (frame_draw_ipc_id),
      never stacking a second request on it. On refusal/timeout draw_win
      defers the whole window (dirty flags kept) instead of compositing the
      cleared ring, so an incomplete decoration never reaches the panel.*/
    proto_t out;
    PF->init(&out);
    ipc_poll_t poll = {0, 0};
    uint32_t waited = 0;
    int ipc_id = ipc_call_try(x->xwm_pid, XWM_CNTL_DRAW_FRAME, &in, true);
    while(ipc_id == IPC_ERROR_RETRY) {
        if(waited >= X_XWM_CALL_BUDGET_US)
            break;
        waited += ipc_poll_pause(&poll);
        ipc_id = ipc_call_try(x->xwm_pid, XWM_CNTL_DRAW_FRAME, &in, true);
    }
    int res = -1;
    if(ipc_id >= 0) {
        poll.tries = 0;
        poll.step = 0;
        while(true) {
            res = ipc_reply_try(x->xwm_pid, ipc_id, &out);
            if(res != IPC_ERROR_RETRY)
                break;
            if(waited >= X_XWM_CALL_BUDGET_US) {
                /*handed over but unanswered: keep it pending, draw_win
                  collects the reply before the next composite*/
                win->frame_draw_ipc_id = ipc_id;
                res = IPC_ERROR_RETRY;
                break;
            }
            waited += ipc_poll_pause(&poll);
        }
    }
    PF->clear(&out);
    if(res == 0) {
        win->backdrop_drawn_generation = win->backdrop_generation;
        win->frame_draw_failed = false;
        xwm_draw_ok(x);
    }
    else {
        win->frame_draw_failed = true;
        xwm_draw_failed(x);
    }
    PF->clear(&in);
}

static void draw_init_desktop(x_t* x, x_display_t *display) {
    graph_draw_dot_pattern(display->g, 0, 0, display->g->w, display->g->h,
            0xff888888, 0xffffffff, 2, 1);
    
    if(x->config.logo != NULL) {
        graph_blt_alpha(x->config.logo, 0, 0, x->config.logo->w, x->config.logo->h,
            display->g, 
            (display->g->w - x->config.logo->w)/2,
            (display->g->h - x->config.logo->h)/2,
            x->config.logo->w,
            x->config.logo->h,
            0xff);
    }
}

/*returns 0 when the desktop actually got drawn: a failed xwm call must
  NOT paint a fallback over the scan-out - the black fill used to stay on
  the panel forever (display->dirty is cleared at the end of the frame),
  with stale cursor save-bands ghosting over it. The caller keeps the
  display dirty instead so the next frame retries the xwm.*/
int draw_desktop(x_t* x, uint32_t display_index) {
    x_display_t *display = &x->displays[display_index];
    if(display->g == NULL)
        return -1;

    if(!check_xwm(x) || x->xwm_down_ms != 0) {
        /*no xwm, or the breaker holds it down: the fallback desktop keeps
          the rebuild complete without waiting on a peer that is not answering*/
        draw_init_desktop(x, display);
        return 0;
    }	
    else if(x->config.logo != NULL) {
        graph_free(x->config.logo);
        x->config.logo = NULL;
    }

    proto_t in;
    PF->format(&in, "i,i,i",
        display->g_shm_id,
        display->g->w,
        display->g->h);

    proto_t out;
    PF->init(&out);
    int res = ipc_call_bounded(x->xwm_pid, XWM_CNTL_DRAW_DESKTOP, &in, &out,
            X_XWM_CALL_BUDGET_US);
    PF->clear(&out);
    PF->clear(&in);
    if(res != 0)
        return -1;
    return 0;
}

/*the rect the drag frame outline is drawn at: the window rect without
  the shadow band, shifted or sized by the drag delta*/
void get_drag_frame_rect(x_t* x, grect_t* r) {
    /*the shadow band only sits in winr where getWinSpace reserved it: framed
      windows only, never edge-to-edge (maximized) ones. A frameless window's
      winr is its workspace rect as is, with nothing to strip off*/
    xwin_t* drag_win = x->current.win_drag;
    int shadow = ((drag_win->xinfo->style & XWIN_STYLE_NO_FRAME) == 0 &&
            drag_win->xinfo->state != XWIN_STATE_MAX) ?
            (int)x->config.xwm_theme.shadow : 0;
    r->x = drag_win->xinfo->winr.x;
    r->y = drag_win->xinfo->winr.y;
    r->w = drag_win->xinfo->winr.w - shadow;
    r->h = drag_win->xinfo->winr.h - shadow;

    if(x->current.drag_state == X_win_DRAG_MOVE)  {
        r->x += x->current.pos_delta.x;
        r->y += x->current.pos_delta.y;
    }
    else if(x->current.drag_state == X_win_DRAG_RESIZE)  {
        r->w += x->current.pos_delta.x;
        r->h += x->current.pos_delta.y;
    }
    else if(x->current.drag_state == X_win_DRAG_RESIZE_LEFT)  {
        /*bottom-left corner: the left edge follows the pointer, the right
          edge stays put, so the rect shifts and narrows by the same travel*/
        r->x += x->current.pos_delta.x;
        r->w -= x->current.pos_delta.x;
        r->h += x->current.pos_delta.y;
    }
}

void draw_drag_frame(x_t* xp, uint32_t display_index) {
    x_display_t *display = &xp->displays[display_index];
    if(display->g == NULL)
        return;

    grect_t r;
    get_drag_frame_rect(xp, &r);

    proto_t in;
    PF->format(&in, "i,i,i,m",
        display->g_shm_id,
        display->g->w,
        display->g->h,
        &r, sizeof(grect_t));

    /*bounded and cosmetic: on timeout the outline is simply missing for this
      step (the saved scene band is still restored), never a parked server.
      The reply is collected so a successful draw is complete before the
      band below is flushed.*/
    if(xwm_usable(xp)) {
        proto_t out;
        PF->init(&out);
        ipc_call_bounded(xp->xwm_pid, XWM_CNTL_DRAW_DRAG_FRAME, &in, &out,
                X_XWM_CALL_BUDGET_US);
        PF->clear(&out);
    }
    PF->clear(&in);
}

/*blit the part of area that falls inside dmg: dmg and area are in frame
  coordinates, the result lands at win_x/win_y on the display*/
/*the strips right of / below the workspace hold the opaque frame ring PLUS
  the shadow; only the shadow part is translucent. The raw winr-minus-wsr
  extent counts the ring too, which for a frameAlpha theme with shadow=0 is
  the WHOLE strip: treating it as shadow would blend the opaque ring once at
  placement and never repaint or restore it, so a lower window's repaint
  wipes the ring and the window below shows through the overlap. Subtract the
  ring (the left inset) so the ring stays in the opaque-copy set.*/
static inline int32_t shadow_right(xwin_t* win) {
    int32_t raw = win->xinfo->winr.w -
            ((win->xinfo->wsr.x - win->xinfo->winr.x) + win->xinfo->wsr.w);
    raw -= (win->xinfo->wsr.x - win->xinfo->winr.x);
    return raw < 0 ? 0 : raw;
}

static inline int32_t shadow_bottom(xwin_t* win) {
    int32_t raw = win->xinfo->winr.h -
            ((win->xinfo->wsr.y - win->xinfo->winr.y) + win->xinfo->wsr.h);
    raw -= (win->xinfo->wsr.x - win->xinfo->winr.x);
    return raw < 0 ? 0 : raw;
}

static inline void blit_win_area(graph_t* g, graph_t* disp_g, int32_t win_x, int32_t win_y,
        const grect_t* dmg, const grect_t* area, bool alpha) {
    grect_t d = *dmg;
    if(!grect_insect(area, &d) || d.w <= 0 || d.h <= 0)
        return;

    if(alpha)
        graph_blt_alpha(g, d.x, d.y, d.w, d.h,
                disp_g, win_x + d.x, win_y + d.y, d.w, d.h, 0xff);
    else
        graph_blt(g, d.x, d.y, d.w, d.h,
                disp_g, win_x + d.x, win_y + d.y, d.w, d.h);
}

/*copy only the fully opaque pixels of area that fall inside dmg. The corner
  squares of a rounded frame hold workspace content whenever the radius
  reaches past the frame edge (round > frameW), so they have to follow every
  content update; the translucent pixels in them - the outside-arc holes and
  the border/shadow AA - are static per placement and already sit blended on
  the display. Copying them would stamp their raw colors over the background,
  blending them again would stack alpha on alpha; skipping both keeps them
  intact while the opaque content catches up.*/
static void blit_win_area_opaque(graph_t* g, graph_t* disp_g, int32_t win_x, int32_t win_y,
        const grect_t* dmg, const grect_t* area) {
    grect_t d = *dmg;
    if(!grect_insect(area, &d) || d.w <= 0 || d.h <= 0)
        return;

    /*the blt helpers clip against the destination internally; this
      hand-rolled loop has to do it itself*/
    grect_t dr = {win_x + d.x, win_y + d.y, d.w, d.h};
    if(!rect_clip_to_graph(disp_g, &dr))
        return;
    d.x = dr.x - win_x;
    d.y = dr.y - win_y;
    d.w = dr.w;
    d.h = dr.h;

    for(int32_t y = 0; y < d.h; y++) {
        const uint32_t* src = &g->buffer[(d.y + y) * g->w + d.x];
        uint32_t* dst = &disp_g->buffer[(win_y + d.y + y) * disp_g->w + win_x + d.x];
        for(int32_t x = 0; x < d.w; x++) {
            if((src[x] & 0xff000000) == 0xff000000)
                dst[x] = src[x];
        }
    }
}

/*blit the rect d (frame coordinates) of the window onto the display,
  sourcing the pixels split up: the workspace part comes straight from
  the buffer the client published (frame_g never received it), everything
  around it comes from frame_g where xwm put the decorations. While the
  background effect blends the window or a translucent frame is drawn
  over the workspace the whole picture only exists in frame_g, so those
  cases fall back to a single source.*/
static void blit_win_part(x_t* x, xwin_t* win, graph_t* disp_g,
        const grect_t* d, bool alpha) {
    if(d->w <= 0 || d->h <= 0)
        return;

    graph_t* ring = win->frame_g;
    if(ring == NULL)
        return;

    int32_t win_x = win->xinfo->winr.x;
    int32_t win_y = win->xinfo->winr.y;

    graph_t* ws = win_comp_src(win);
    if(win_bg_effect_active(x, win) || frame_cuts_ws(x, win) ||
            ws == NULL || ws_blur_active(x, win)) {
        if(alpha)
            graph_blt_alpha(ring, d->x, d->y, d->w, d->h,
                    disp_g, win_x + d->x, win_y + d->y, d->w, d->h, 0xff);
        else
            graph_blt(ring, d->x, d->y, d->w, d->h,
                    disp_g, win_x + d->x, win_y + d->y, d->w, d->h);
        return;
    }

    int32_t ox = win->xinfo->wsr.x - win->xinfo->winr.x;
    int32_t oy = win->xinfo->wsr.y - win->xinfo->winr.y;

    int32_t d1 = d->x, d2 = d->x + d->w;
    int32_t e1 = d->y, e2 = d->y + d->h;
    int32_t w1 = ox, w2 = ox + (int32_t)win->xinfo->wsr.w;
    int32_t n1 = oy, n2 = oy + (int32_t)win->xinfo->wsr.h;

    /*the part of d inside the workspace: straight from the published buffer*/
    int32_t ix1 = d1 > w1 ? d1 : w1;
    int32_t iy1 = e1 > n1 ? e1 : n1;
    int32_t ix2 = d2 < w2 ? d2 : w2;
    int32_t iy2 = e2 < n2 ? e2 : n2;
    if(ix1 < ix2 && iy1 < iy2) {
        if(alpha)
            graph_blt_alpha(ws, ix1 - ox, iy1 - oy, ix2 - ix1, iy2 - iy1,
                    disp_g, win_x + ix1, win_y + iy1, ix2 - ix1, iy2 - iy1, 0xff);
        else
            graph_blt(ws, ix1 - ox, iy1 - oy, ix2 - ix1, iy2 - iy1,
                    disp_g, win_x + ix1, win_y + iy1, ix2 - ix1, iy2 - iy1);
    }

    /*the parts of d outside the workspace: up to four bands from frame_g*/
    grect_t bands[4];
    uint32_t num = 0;
    int32_t y0 = e1 > n1 ? e1 : n1;
    int32_t y1 = e2 < n2 ? e2 : n2;
    if(e1 < n1) //top
        bands[num++] = (grect_t){d1, e1, d2 - d1, (n1 < e2 ? n1 : e2) - e1};
    if(n2 < e2) //bottom
        bands[num++] = (grect_t){d1, n2 > e1 ? n2 : e1, d2 - d1, e2 - (n2 > e1 ? n2 : e1)};
    if(y0 < y1) {
        if(d1 < w1) //left
            bands[num++] = (grect_t){d1, y0, (w1 < d2 ? w1 : d2) - d1, y1 - y0};
        if(w2 < d2) //right
            bands[num++] = (grect_t){w2 > d1 ? w2 : d1, y0, d2 - (w2 > d1 ? w2 : d1), y1 - y0};
    }
    for(uint32_t i = 0; i < num; i++) {
        grect_t* b = &bands[i];
        if(b->w <= 0 || b->h <= 0)
            continue;
        if(alpha)
            graph_blt_alpha(ring, b->x, b->y, b->w, b->h,
                    disp_g, win_x + b->x, win_y + b->y, b->w, b->h, 0xff);
        else
            graph_blt(ring, b->x, b->y, b->w, b->h,
                    disp_g, win_x + b->x, win_y + b->y, b->w, b->h);
    }
}

/*out_dmg gets the area of disp_g the window actually touched.
  returns 0 on a completed composite, 1 when the decoration draw is still in
  flight or did not complete within the budget: frame_g is cleared or being
  written by xwm, so the window is left untouched (dirty flags kept, no
  commit, disp_g unmodified) and owed to the next step - compositing an
  incomplete ring would flash an undecorated window, and compositing over a
  live decoration write would tear the frame.*/
int draw_win(graph_t* disp_g, x_t* x, xwin_t* win, grect_t* out_dmg) {
    /*collect a pending DRAW_FRAME before anything else: no ring clear, no
      backdrop restore, no composite while xwm may still write frame_g, and
      no second request stacked on it (its backdrop shm may be recycled by
      the time a stacked draw runs). Bounded like every xwm call: a wedged
      peer defers this window step after step, never parks the server.*/
    if(win->frame_draw_ipc_id >= 0) {
        proto_t out;
        PF->init(&out);
        int res;
        if(x->xwm_down_ms != 0 && check_xwm(x)) {
            /*degraded: a wedged peer gets one non-blocking collect, never
              the budget. Still in flight -> skip this window (its ring may
              be written late); the rest of the scene composites and flushes
              without it instead of the whole display freezing.*/
            res = ipc_reply_try(x->xwm_pid, win->frame_draw_ipc_id, &out);
            if(res == IPC_ERROR_RETRY) {
                PF->clear(&out);
                return 1;
            }
        }
        else {
            ipc_poll_t poll = {0, 0};
            uint32_t waited = 0;
            while(true) {
                res = ipc_reply_try(x->xwm_pid, win->frame_draw_ipc_id, &out);
                if(res != IPC_ERROR_RETRY)
                    break;
                if(waited >= X_XWM_CALL_BUDGET_US) {
                    PF->clear(&out);
                    xwm_draw_failed(x);
                    return 1; //still in flight: defer the whole window
                }
                waited += ipc_poll_pause(&poll);
            }
        }
        PF->clear(&out);
        win->frame_draw_ipc_id = -1;
        if(res == 0) {
            /*the late draw painted the backdrop of ITS request, which may
              already be superseded: do NOT claim the current generation was
              drawn - the mismatch keeps the next step rebuilding fresh*/
            win->frame_draw_failed = false;
            xwm_draw_ok(x);
        }
        else {
            /*the late draw died or was aborted: the ring may be half painted.
              A responsive xwm owes a full rebuild - defer now (the ring is not
              compositable), the flags are kept for the next step. A dead or
              degraded one falls through to the decoration-less composite with
              the half-painted ring dropped; nothing is owed to a WM that is
              gone or not answering.*/
            win->frame_full = true;
            if(xwm_usable(x)) {
                win->frame_draw_failed = true;
                xwm_draw_failed(x);
                return 1;
            }
            clear_frame_ring(win);
        }
    }

    win_mark_frame_dirty(x, win);
    win->bands_kept = false;

    /*during a bottom-to-top rebuild the display under the window holds only
      what is below it right now, and a changed placement exposes a place the
      window never covered: both are clean backdrop worth snapshotting*/
    x_display_t* bd = &x->displays[win->xinfo->display_index];
    bool bd_refresh = win_keeps_backdrop(x, win) && bd->dirty;
    if(bd_refresh)
        capture_backdrop(x, win, &win->xinfo->winr);
    bool restored = !bd->dirty && win->backdrop_valid &&
            (win->xinfo->alpha || win->frame_full);

    /*damage-band fast path: the client published exactly which part of its
      workspace changed (ws_damage). When everything the full-frame blend
      depends on is unchanged - the backdrop below is the same snapshot the
      frost cache was built from, the decoration ring is retained, the
      window has not moved - the backdrop restore, the frame rebuild and the
      final blend can all shrink to that band: the display outside it still
      holds the correct previous composite. Any structural change (move,
      resize, title/theme change, desktop repaint, fresh backdrop capture)
      breaks one of the gates and the whole window is recomposited as before.*/
    grect_t band = {0, 0, 0, 0};
    bool band_ok = false;
    if(restored && win->frame_g != NULL &&
            win->xinfo->alpha && x->xwm_retained_decorations &&
            win->frame_dirty && !win->frame_full &&
            !win_bg_effect_active(x, win) &&
            win->backdrop_drawn_generation == win->backdrop_generation &&
            win->xinfo->ws_damage_valid &&
            win->shadow_valid &&
            memcmp(&win->shadow_rect, &win->xinfo->winr, sizeof(grect_t)) == 0) {
        grect_t ws_bounds = {0, 0, (int32_t)win->xinfo->wsr.w, (int32_t)win->xinfo->wsr.h};
        band = win->xinfo->ws_damage;
        if(grect_insect(&ws_bounds, &band)) {
            band.x += win->xinfo->wsr.x - win->xinfo->winr.x;
            band.y += win->xinfo->wsr.y - win->xinfo->winr.y;
            band_ok = true;
        }
    }

    /*opaque framed windows have no frost/backdrop dependency: while the
      decoration ring is untouched (frame_dirty clear), no background effect
      or ws blur mixes what is below into the picture, and the placement
      matches the last composite (shadow_rect), the display outside the band
      still holds the correct previous pixels, so the same shrink applies.
      Without this every press/hover recomposited and flushed whole frame.*/
    if(!band_ok && !win->xinfo->alpha && win->frame_g != NULL &&
            !win->frame_dirty && !win->frame_full &&
            !win_bg_effect_active(x, win) && !ws_blur_active(x, win) &&
            win->xinfo->ws_damage_valid &&
            win->shadow_valid &&
            memcmp(&win->shadow_rect, &win->xinfo->winr, sizeof(grect_t)) == 0) {
        grect_t ws_bounds = {0, 0, (int32_t)win->xinfo->wsr.w, (int32_t)win->xinfo->wsr.h};
        band = win->xinfo->ws_damage;
        if(grect_insect(&ws_bounds, &band)) {
            band.x += win->xinfo->wsr.x - win->xinfo->winr.x;
            band.y += win->xinfo->wsr.y - win->xinfo->winr.y;
            band_ok = true;
        }
    }

    /*the backdrop handed to xwm is only byte-stable across frames when it was
      not recaptured here; a fresh capture means what sits below changed, so
      the frost has to be rebuilt and the decoration cannot be reduced to
      corners-only. Issued BEFORE the backdrop restore below: on a budget
      expiry the window is deferred with disp_g untouched, so no half-drawn
      or decoration-less picture can ever reach the panel. The restore only
      writes disp_g, which nothing here reads back (an alpha window's
      DRAW_FRAME source is its private backdrop, never the display).*/
    prepare_win_content(x, win, win->backdrop_valid &&
            win->backdrop_drawn_generation == win->backdrop_generation,
            band_ok ? &band : NULL);

    /*the decoration draw did not complete within the budget: frame_g is
      cleared or still being written by xwm, so compositing it now would flash
      an undecorated window (or tear over the live write). Defer the whole
      window - dirty flags kept, no commit, disp_g untouched - and owe it to
      the next step. A dead xwm falls through to the decoration-less
      composite; so does the breaker's degraded mode (retained ring, fresh
      content) - a wedged peer must not hold the window hostage forever.*/
    if(win->frame_draw_ipc_id >= 0 ||
            (win->frame_draw_failed && xwm_usable(x)))
        return 1;
    win->frame_draw_failed = false;

    if(restored) {
        grect_t rr = win->backdrop_visible;
        if(band_ok) {
            /*only the band gets re-blended below, so only the band needs the
              clean backdrop; outside it the previous blend stays valid*/
            grect_t bd_band = {win->xinfo->winr.x + band.x,
                    win->xinfo->winr.y + band.y, band.w, band.h};
            if(!grect_insect(&bd_band, &rr))
                rr.w = rr.h = 0;
        }
        if(rr.w > 0 && rr.h > 0)
            graph_blt(win->backdrop, rr.x - win->xinfo->winr.x,
                    rr.y - win->xinfo->winr.y, rr.w, rr.h,
                    disp_g, rr.x, rr.y, rr.w, rr.h);
    }

    /*the published frame is accepted whole on every update, so the whole
      window gets recomposited (in frame_g coordinates) - unless the damage
      band gate above confined the change to a sub-rect*/
    grect_t dmg = {0, 0, win->xinfo->winr.w, win->xinfo->winr.h};
    if(band_ok)
        dmg = band;

    /*unless the background effect or a translucent frame keeps the whole
      picture inside frame_g, that graph only holds the decorations here:
      the workspace pixels are composited straight from the buffer the
      client published. blit_win_part does that split for every rect handed
      to it.*/
    graph_t* g = win->frame_g;
	/*Fullscreen/no-decoration windows have no decoration ring.  Composite
	 * their published workspace directly; this also lets the server omit the
	 * otherwise redundant display-sized frame_g allocation.*/
	if(g == NULL && win_decoration_less(win) &&
			!win_bg_effect_active(x, win) && !ws_blur_active(x, win)) {
		graph_t* ws = win_comp_src(win);
		if(ws != NULL && ws->buffer != NULL) {
			graph_blt(ws, 0, 0, ws->w, ws->h, disp_g,
					win->xinfo->winr.x, win->xinfo->winr.y,
					win->xinfo->wsr.w, win->xinfo->wsr.h);
		}
	}
    if(g != NULL) {
        grect_t bounds = {0, 0, g->w, g->h};
        if(!grect_insect(&bounds, &dmg)) {
            dmg.w = 0;
            dmg.h = 0;
        }
        else if(win->xinfo->alpha || restored) {
            /*The full visible backdrop was restored above (after the
              decoration draw completed). Blend every pixel exactly once,
              including shadow/corners.*/
            blit_win_part(x, win, disp_g, &dmg, true);
            win->shadow_valid = true;
            win->shadow_rect = win->xinfo->winr;
        }
        else if(x->config.xwm_theme.shadow > 0 &&
                !x->config.xwm_theme.frameAlpha) {
            /*everything is opaque except the shadow, and the shadow only
              lives in the strips right of and below the workspace: copy the
              rest with a plain blit and blend just those strips*/
            int32_t s_right = shadow_right(win);
            int32_t s_bottom = shadow_bottom(win);

            grect_t inner = {0, 0, g->w - s_right, g->h - s_bottom};
            grect_t right = {g->w - s_right, 0, s_right, g->h};
            grect_t bottom = {0, g->h - s_bottom, g->w - s_right, s_bottom};

            grect_t d = dmg;
            if(grect_insect(&inner, &d))
                blit_win_part(x, win, disp_g, &d, false);

            /*the bands already sit blended on the display: blending them
              again would put shadow on shadow and darken them further, so
              they are only touched again once what is below them was
              repainted (which invalidates the flag) or the window moved*/
            bool bands_ok = win->shadow_valid &&
                    memcmp(&win->shadow_rect, &win->xinfo->winr, sizeof(grect_t)) == 0;
            if(!bands_ok) {
                /*the bands are missing on the display, so they get blended
                  whole*/
                grect_t whole = {0, 0, g->w, g->h};
                blit_win_area(g, disp_g, win->xinfo->winr.x, win->xinfo->winr.y,
                        &whole, &right, true);
                blit_win_area(g, disp_g, win->xinfo->winr.x, win->xinfo->winr.y,
                        &whole, &bottom, true);
                win->shadow_valid = true;
                memcpy(&win->shadow_rect, &win->xinfo->winr, sizeof(grect_t));
            }
            win->bands_kept = bands_ok;
        }
        else if(frame_cuts_ws(x, win)) {
            /*for themed alpha frames the whole picture gets rebuilt in
              frame_g (the rounded corners are cut into the content there).
              The ring is opaque apart from the corner arcs (border, title
              and the workspace strips under the ring), so copy it on every
              update; only the four corner squares and the shadow bands are
              translucent and get blended once per placement, while the
              background below them is pristine. Re-blending them on every
              content update would stack alpha on alpha and darken them
              until the next full repaint resets it (the flicker). The edge
              width follows the larger of frame width and round radius.
              Edge-to-edge windows (maximized/fullscreen) have no
              translucent frame pixels and must not take this path: their
              frame_g holds no content.*/
            int32_t edge = (int32_t)x->config.xwm_theme.frameW;
            if((int32_t)x->config.xwm_theme.round > edge)
                edge = (int32_t)x->config.xwm_theme.round;
            if(edge > g->w/2)
                edge = g->w/2;
            if(edge > g->h/2)
                edge = g->h/2;

            if(edge > 0) {
                int32_t wx = win->xinfo->winr.x;
                int32_t wy = win->xinfo->winr.y;
                int32_t round = (int32_t)x->config.xwm_theme.round;
                int32_t s_right = shadow_right(win);
                int32_t s_bottom = shadow_bottom(win);

                /*the frame rect: winr without the shadow bands*/
                int32_t fw = g->w - s_right;
                int32_t fh = g->h - s_bottom;
                if(round > fw/2) round = fw/2;
                if(round > fh/2) round = fh/2;
                if(round < 0) round = 0;

                /*opaque parts of the ring, plain copies every update*/
                grect_t top = {round, 0, fw - 2*round, edge};
                grect_t bottom = {round, fh - edge, fw - 2*round, edge};
                grect_t left = {0, round, edge, fh - 2*round};
                grect_t right = {fw - edge, round, edge, fh - 2*round};
                grect_t mid = {edge, edge, fw - 2*edge, fh - 2*edge};

                blit_win_area(g, disp_g, wx, wy, &dmg, &top, false);
                blit_win_area(g, disp_g, wx, wy, &dmg, &bottom, false);
                blit_win_area(g, disp_g, wx, wy, &dmg, &left, false);
                blit_win_area(g, disp_g, wx, wy, &dmg, &right, false);
                grect_t d = dmg;
                if(grect_insect(&mid, &d))
                    blit_win_part(x, win, disp_g, &d, false);

                /*translucent parts: the corner squares hold the arc AA (and
                  the shadow wrap at the bottom right), the bands hold the
                  straight shadow. Blend them only while they are not on the
                  display for this placement yet.*/
                bool decor_ok = win->shadow_valid &&
                        memcmp(&win->shadow_rect, &win->xinfo->winr,
                               sizeof(grect_t)) == 0;
                if(!decor_ok) {
                    grect_t whole = {0, 0, g->w, g->h};
                    grect_t c0 = {0, 0, round, round};
                    grect_t c1 = {fw - round, 0, round, round};
                    grect_t c2 = {0, fh - round, round, round};
                    grect_t c3 = {fw - round, fh - round, round, round};
                    grect_t sr = {fw, 0, s_right, g->h};
                    grect_t sb = {0, fh, fw, s_bottom};
                    blit_win_area(g, disp_g, wx, wy, &whole, &c0, true);
                    blit_win_area(g, disp_g, wx, wy, &whole, &c1, true);
                    blit_win_area(g, disp_g, wx, wy, &whole, &c2, true);
                    blit_win_area(g, disp_g, wx, wy, &whole, &c3, true);
                    blit_win_area(g, disp_g, wx, wy, &whole, &sr, true);
                    blit_win_area(g, disp_g, wx, wy, &whole, &sb, true);
                    win->shadow_valid = true;
                    memcpy(&win->shadow_rect, &win->xinfo->winr,
                           sizeof(grect_t));
                }
                else {
                    /*the placement-time blend left the corners on the
                      display, but the squares are not all decoration:
                      where the radius reaches past the frame edge they hold
                      workspace content (and the top ones hold title bar),
                      which changed under them. Refresh exactly those pixels
                      - the opaque ones - and leave the translucent arc and
                      shadow crescents to the placement blend.*/
                    grect_t c0 = {0, 0, round, round};
                    grect_t c1 = {fw - round, 0, round, round};
                    grect_t c2 = {0, fh - round, round, round};
                    grect_t c3 = {fw - round, fh - round, round, round};
                    blit_win_area_opaque(g, disp_g, wx, wy, &dmg, &c0);
                    blit_win_area_opaque(g, disp_g, wx, wy, &dmg, &c1);
                    blit_win_area_opaque(g, disp_g, wx, wy, &dmg, &c2);
                    blit_win_area_opaque(g, disp_g, wx, wy, &dmg, &c3);
                }
                win->bands_kept = decor_ok;
            }
            else {
                blit_win_part(x, win, disp_g, &dmg, false);
            }
        }
        else {
            blit_win_part(x, win, disp_g, &dmg, false);
        }
    }

    out_dmg->x = win->xinfo->winr.x + dmg.x;
    out_dmg->y = win->xinfo->winr.y + dmg.y;
    out_dmg->w = dmg.w;
    out_dmg->h = dmg.h;

    win->dirty = false;
    win->frame_dirty = false;
    win->frame_full = false;
    /*the damage hint describes the frame just composited: consume it so a
      later draw (e.g. after being uncovered) never shrinks to a stale rect*/
    win->xinfo->ws_damage_valid = 0;
    return 0;
}

/*a region was just repainted fresh; where it reaches into the translucent
  parts of the windows above (shadow bands, and for alpha frames the corner
  squares with the arc AA), their translucency has been wiped away or sits
  blended on top of stale pixels. Repair exactly those parts while the
  background is still pristine: re-blending a whole band later would double
  the shadow on the parts that were left alone. Not needed while the whole
  display is being rebuilt: that pass repaints every window bottom to top,
  so each one blends its bands onto a fresh background itself.*/
void refresh_shadows_above(x_t* x, xwin_t* below, const grect_t* region) {
    int32_t shadow = x->config.xwm_theme.shadow;
    int32_t round = x->config.xwm_theme.round;
    bool frame_alpha = x->config.xwm_theme.frameAlpha;

    /*the sub-rects of region that below actually overwrote with opaque
      pixels this pass. Where below kept its translucent decoration (the
      shadow bands, and for alpha frames the corner crescents) the display
      still carries the previous blend of the windows above it: capturing
      that into a backdrop, or re-blending over it, stacks alpha on alpha
      until the strips turn black. What an opaque-only update rewrote is
      the frame rect (winr without the shadow bands) minus the four corner
      squares, which decomposes into three slabs.*/
    grect_t fresh[3];
    uint32_t fresh_num = 0;
    if(!below->bands_kept) {
        fresh[fresh_num++] = *region;
    }
    else {
        const grect_t* winr = &below->xinfo->winr;
        int32_t s_right = shadow_right(below);
        int32_t s_bottom = shadow_bottom(below);
        int32_t fw = winr->w - s_right;
        int32_t fh = winr->h - s_bottom;
        int32_t cr = 0;
        if(frame_cuts_ws(x, below)) {
            cr = round;
            if(cr > fw/2) cr = fw/2;
            if(cr > fh/2) cr = fh/2;
            if(cr < 0) cr = 0;
        }
        grect_t slabs[3];
        uint32_t slab_num;
        if(cr <= 0) {
            slabs[0] = (grect_t){winr->x, winr->y, fw, fh};
            slab_num = 1;
        }
        else {
            slabs[0] = (grect_t){winr->x + cr, winr->y, fw - 2*cr, cr};
            slabs[1] = (grect_t){winr->x, winr->y + cr, fw, fh - 2*cr};
            slabs[2] = (grect_t){winr->x + cr, winr->y + fh - cr,
                    fw - 2*cr, cr};
            slab_num = 3;
        }
        for(uint32_t i = 0; i < slab_num; i++) {
            grect_t f = slabs[i];
            if(f.w <= 0 || f.h <= 0)
                continue;
            if(!grect_insect(region, &f) || f.w <= 0 || f.h <= 0)
                continue;
            fresh[fresh_num++] = f;
            if(fresh_num == 3)
                break;
        }
        if(fresh_num == 0)
            return; /*nothing opaque was rewritten: nothing to refresh*/
    }

    x_display_t* display = &x->displays[below->xinfo->display_index];
    xwin_t* w = below->next;
    while(w != NULL) {
        if(w->ready && w->xinfo != NULL && w->xinfo->visible &&
                w->xinfo->display_index == below->xinfo->display_index &&
                w->frame_g != NULL) {
            bool overlaps = false;
            for(uint32_t i = 0; i < fresh_num; i++) {
                grect_t d = fresh[i];
                if(grect_insect(&w->xinfo->winr, &d) && rect_is_valid(&d))
                    overlaps = true;
            }
            if(!overlaps) {
                w = w->next;
                continue;
            }
            /*the slabs were just repainted fresh from below upwards, so the
              display in them holds exactly what is below w: refresh w's
              backdrop before its own translucent parts get re-blended*/
            for(uint32_t i = 0; i < fresh_num; i++)
                capture_backdrop(x, w, &fresh[i]);
            w->dirty = true;
            if(w->xinfo->alpha) {
                /*a translucent window keeps its whole picture blended on the
                  display, so a fresh repaint below wipes content and shadow
                  alike: refresh the intersection with what was just
                  repainted, not just the decoration bands*/
                for(uint32_t i = 0; i < fresh_num; i++) {
                    grect_t d = fresh[i];
                    d.x -= w->xinfo->winr.x;
                    d.y -= w->xinfo->winr.y;
                    grect_t bounds = {0, 0, w->xinfo->winr.w, w->xinfo->winr.h};
                    if(grect_insect(&bounds, &d))
                        blit_win_part(x, w, display->g, &d, true);
                }
                w = w->next;
                continue;
            }
            int32_t s_right = shadow_right(w);
            int32_t s_bottom = shadow_bottom(w);

            bool has_bands = shadow > 0 && (s_right > 0 || s_bottom > 0);
            bool has_corners = frame_cuts_ws(x, w) && frame_alpha && round > 0;
            /*Restore the intervening opaque picture too before taking the
              next window's snapshot; otherwise it would capture pixels from
              below this window through its opaque interior.*/
            int fw = w->frame_g->w - s_right;
            int fh = w->frame_g->h - s_bottom;
            int cr = has_corners ? round : 0;
            if(cr > fw/2) cr = fw/2;
            if(cr > fh/2) cr = fh/2;
            grect_t opaque[3] = {{cr, 0, fw-2*cr, cr},
                {0, cr, fw, fh-2*cr}, {cr, fh-cr, fw-2*cr, cr}};
            for(uint32_t i = 0; i < fresh_num; i++) {
                grect_t d = fresh[i];
                d.x -= w->xinfo->winr.x;
                d.y -= w->xinfo->winr.y;
                for(int j = 0; j < 3; j++) {
                    grect_t part = opaque[j];
                    if(grect_insect(&d, &part) && rect_is_valid(&part))
                        blit_win_part(x, w, display->g, &part, false);
                }
            }
            if(has_bands || has_corners) {
                bool bands_ok = w->shadow_valid &&
                        memcmp(&w->shadow_rect, &w->xinfo->winr, sizeof(grect_t)) == 0;
                if(bands_ok) {
                    /*the untouched parts of the bands are still fine: fix
                      only what the fresh slabs wiped*/
                    for(uint32_t i = 0; i < fresh_num; i++) {
                        grect_t d = fresh[i];
                        d.x -= w->xinfo->winr.x;
                        d.y -= w->xinfo->winr.y;
                        if(has_bands) {
                            grect_t right = {w->frame_g->w - s_right, 0, s_right, w->frame_g->h};
                            grect_t bottom = {0, w->frame_g->h - s_bottom,
                                    w->frame_g->w - s_right, s_bottom};
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &right, true);
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &bottom, true);
                        }
                        if(has_corners) {
                            int32_t fw = w->frame_g->w - s_right;
                            int32_t fh = w->frame_g->h - s_bottom;
                            int32_t r = round;
                            if(r > fw/2) r = fw/2;
                            if(r > fh/2) r = fh/2;
                            grect_t c0 = {0, 0, r, r};
                            grect_t c1 = {fw - r, 0, r, r};
                            grect_t c2 = {0, fh - r, r, r};
                            grect_t c3 = {fw - r, fh - r, r, r};
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &c0, true);
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &c1, true);
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &c2, true);
                            blit_win_area(w->frame_g, display->g,
                                    w->xinfo->winr.x, w->xinfo->winr.y,
                                    &d, &c3, true);
                        }
                    }
                }
                else {
                    /*the bands were never blended for this placement: the
                      window has to paint them whole on its own draw*/
                    w->dirty = true;
                }
            }
        }
        w = w->next;
    }
}
