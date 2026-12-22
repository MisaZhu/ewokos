/*the per-display repaint pipeline: dirty rect collection, compositing
  order, cursor overlay and the flush to the fb daemon*/
#include "xoverview.h"
#include "xpinyin.h"
#include <string.h>
#include <ewoksys/kernel_tic.h>
#include "xrepaint.h"
#include "xrender.h"
#include "xwin.h"
#include "xmotion.h"
#include "xgpu.h"

#define X_REPAINT_DIRTY_MAX 16

static void x_repaint_add_dirty(graph_t* g, grect_t* rects, uint32_t* num, const grect_t* r) {
    grect_t dirty = *r;
    if(!rect_is_valid(&dirty) || !rect_clip_to_graph(g, &dirty))
        return;

    for(uint32_t i = 0; i < *num; i++) {
        if(rect_contains(&rects[i], &dirty))
            return;
        if(rect_overlap_or_touch(&rects[i], &dirty)) {
            rect_union_to(&rects[i], &dirty);
            uint32_t j = 0;
            while(j < *num) {
                if(i == j) {
                    j++;
                    continue;
                }
                if(rect_overlap_or_touch(&rects[i], &rects[j])) {
                    rect_union_to(&rects[i], &rects[j]);
                    (*num)--;
                    rects[j] = rects[*num];
                    /*the growing union sat in the last slot: the swap-with-
                      last removal just moved it into slot j — follow it, or
                      i keeps growing a dead slot and the live copy gets
                      merged away against its own ghost, losing the whole
                      accumulated region*/
                    if(i == *num)
                        i = j;
                    j = 0;
                    continue;
                }
                j++;
            }
            return;
        }
    }

    if(*num < X_REPAINT_DIRTY_MAX) {
        rects[*num] = dirty;
        (*num)++;
        return;
    }

    rect_union_to(&rects[0], &dirty);
}

/*the fb control block only carries DISPLAY_DIRTY_MAX rects, so merge the
  cheapest pairs together until they fit; without this the daemon has to
  push the whole framebuffer to the panel*/
static uint32_t pack_dirty_rects(const grect_t* rects, uint32_t num,
        grect_t* out, uint32_t max) {
    if(num <= max) {
        memcpy(out, rects, num * sizeof(grect_t));
        return num;
    }

    memcpy(out, rects, max * sizeof(grect_t));
    for(uint32_t i = max; i < num; i++) {
        uint32_t best = 0;
        int64_t best_cost = -1;
        for(uint32_t j = 0; j < max; j++) {
            grect_t u = out[j];
            rect_union_to(&u, &rects[i]);
            int64_t cost = (int64_t)u.w * u.h - (int64_t)out[j].w * out[j].h;
            if(best_cost < 0 || cost < best_cost) {
                best_cost = cost;
                best = j;
            }
        }
        rect_union_to(&out[best], &rects[i]);
    }
    return max;
}

static inline void x_get_cursor_rect(x_t* x, grect_t* r, bool old_pos) {
    int32_t cx = old_pos ? x->cursor.old_pos.x : x->cursor.cpos.x;
    int32_t cy = old_pos ? x->cursor.old_pos.y : x->cursor.cpos.y;
    r->x = cx - x->cursor.offset.x;
    r->y = cy - x->cursor.offset.y;
    r->w = x->cursor.size.w;
    r->h = x->cursor.size.h;
}

void hide_cursor(x_t* x) {
    x_display_t* display = &x->displays[x->current_display];
    if(display->g == NULL)
        return;

    if(x->cursor.saved == NULL) {
        x->cursor.saved = graph_new(NULL, x->cursor.size.w, x->cursor.size.h);
        graph_blt(display->g,
                x->cursor.old_pos.x - x->cursor.offset.x,
                x->cursor.old_pos.y - x->cursor.offset.y,
                x->cursor.size.w,
                x->cursor.size.h,
                x->cursor.saved,
                0,
                0, 
                x->cursor.size.w,
                x->cursor.size.h);
    }
    else  {
        graph_blt(x->cursor.saved,
                0,
                0,
                x->cursor.size.w,
                x->cursor.size.h,
                display->g,
                x->cursor.old_pos.x - x->cursor.offset.x,
                x->cursor.old_pos.y - x->cursor.offset.y,
                x->cursor.size.w,
                x->cursor.size.h);
    }
}

static inline void refresh_cursor(x_t* x) {
    x_display_t* display = &x->displays[x->current_display];
    if(display->g == NULL || !x->show_cursor || x->cursor.saved == NULL)
        return;
    int32_t mx = x->cursor.cpos.x - x->cursor.offset.x;
    int32_t my = x->cursor.cpos.y - x->cursor.offset.y;
    int32_t mw = x->cursor.saved->w;
    int32_t mh = x->cursor.saved->h;

    graph_blt(display->g, mx, my, mw, mh,
            x->cursor.saved, 0, 0, mw, mh);

    draw_cursor(display->g, &x->cursor, mx, my, x->mouse_state.busy);

    x->cursor.old_pos.x = x->cursor.cpos.x;
    x->cursor.old_pos.y = x->cursor.cpos.y;
}

/* X_NOT_READY_TIMEOUT_MS lives in xserver.h: all_win_ready below and the
   stuck-window repaint request in x_poll_updates share the same budget */

static bool all_win_ready(x_t* x) {
    uint64_t now = kernel_tic_ms(0);
    xwin_t* win = x->win_head;
    while(win != NULL) {
        if(!x_motion_owns(win) && win->xinfo != NULL && !win->off_space && win->xinfo->visible && !win->ready) {
            if(win->not_ready_ms == 0) {
                win->not_ready_ms = (now == 0) ? 1 : now;
                return false;
            }
            if((now - win->not_ready_ms) < X_NOT_READY_TIMEOUT_MS)
                return false;
            /* stuck too long: stop holding every other window hostage */
        }
        /* x_poll_updates owns the retry clock while the snapshot moves. */
        else if(!x_motion_owns(win) && win->not_ready_ms != 0) {
            win->not_ready_ms = 0;
        }
        win = win->next;
    }
    return true;
}

/*the compositor reads each client's own buffer now, so a window whose painter
  is mid-frame must not be composited: its pixels are half-drawn. A published
  frame is always readable - the server owns that buffer until x_update_commit
  hands it back. Otherwise libx's painting flag says whether the client may be
  writing it, and that flag is bracketed around both client styles (on_repaint
  apps draw inside xwin_repaint, framebuffer-style ones draw between presents).
  A client that goes idle after its last frame leaves the flag set for good, so
  the wait is bounded instead of stalling every repaint behind it.*/
#define X_PAINT_TIMEOUT_MS 100

static bool win_src_stable(x_t* x, xwin_t* win) {
    (void)x;
    if(win->xinfo == NULL)
        return false;

    if(win->xinfo->update_requested || !win->xinfo->painting) {
        win->paint_ms = 0;
        return true;
    }

    uint64_t now = kernel_tic_ms(0);
    if(win->paint_ms == 0) {
        win->paint_ms = (now == 0) ? 1 : now;
        return false;
    }
    /*stuck painting: either a genuinely slow renderer or an idle client that
      never published again. It is not going to clear the flag by itself, and
      in the idle case the buffer already holds a complete frame, so stop
      waiting - the same trade X_NOT_READY_TIMEOUT_MS makes above.*/
    return (now - win->paint_ms) >= X_PAINT_TIMEOUT_MS;
}

static bool x_is_hide_cursor_on_win(x_t* x) {
    xwin_t* win = get_top_focus_win(x, false);
    if(win == NULL)
        return false;
    if(!win->xinfo->hide_cursor)
        return false;

    int32_t mx = x->cursor.cpos.x;
    int32_t my = x->cursor.cpos.y;

    if(mx < win->xinfo->wsr.x || mx > (win->xinfo->wsr.x + win->xinfo->wsr.w) ||
            my < win->xinfo->wsr.y || my > (win->xinfo->wsr.y + win->xinfo->wsr.h))
        return false;
    return true;
}

/*immediate cursor redraw for input latency: composites just the cursor
  into the scan-out buffer and posts a non-blocking dirty flush, so a
  mouse move shows up at event rate instead of one paced frame late.
  Runs inside the input IPC handler (a worker thread holding the server
  lock), so it must never block and must never touch the buffer or the
  ctrl dirty list while a push/flush is in flight - skipped then, and
  the frame path retries it via display->cursor_task.

  The flush is fire-and-forget (IPC_NON_RETURN): the daemon consumes the
  dirty list when it PROCESSES the queued flush, not when it was issued.
  If the flush cannot run at all (device busy) the cursor rects are kept
  in display->cursor_pending and false is returned, so the caller keeps
  cursor_task set and the frame path re-declares them on its blocking
  flush - otherwise the old cursor position's restore rect would be lost
  and its image would stay on the panel (ghost cursor).*/
bool x_cursor_redraw_now(x_t* x, uint32_t display_index) {
    x_display_t* display = &x->displays[display_index];
    if(!display->active || display->g == NULL || x->current_display != display_index)
        return false;

    bool visible = (x->show_cursor || x->mouse_state.busy) &&
            !x_is_hide_cursor_on_win(x);
    /* A PNG mouse cursor ignores the button state. Busy/theme changes
       invalidate saved. Touch and raw cursors change on press/release.
       A missed push must be repaired even when the position matches. */
    if(visible && x->cursor.type == CURSOR_MOUSE && x->cursor.saved &&
            (x->mouse_state.busy ? x->cursor.img_busy : x->cursor.img) &&
            !display->cursor_pending_num &&
            x->cursor.old_pos.x == x->cursor.cpos.x &&
            x->cursor.old_pos.y == x->cursor.cpos.y)
        return true;

    /* Title/resize feedback already paints the pointer with the overlay.
       A separate cursor push competes for the same display slot. Leave
       cursor_task armed for x_repaint. Limit queued rects to capacity. */
    if((x->current.win_drag && x->current.drag_state) ||
            display->cursor_pending_num > 4 || display->flush_inflight ||
            display_busy(&display->display))
        return false;
    /*saved == NULL means no cursor image is on screen: with the pointer
      turned off there is nothing to erase (and hide_cursor must not run -
      it would capture a background band for a cursor that was never drawn)*/
    if(!visible && x->cursor.saved == NULL)
        return false;

    /*2 current cursor rects + up to 4 pending from earlier skipped flushes;
      display_set_dirty turns an overflow (> DISPLAY_DIRTY_MAX) into a
      full-frame flush, so nothing is ever silently dropped*/
    grect_t dirty[6];
    uint32_t dirty_num = 0;
    grect_t r;
    x_get_cursor_rect(x, &r, true);
    dirty[dirty_num++] = r;
    hide_cursor(x);

    if(!visible) {
        /*the pointer was just turned off (touch input) or moved onto a
          hide-cursor window: the hide above restored the scene under the
          last-drawn cursor - drop the saved band so it is not drawn again,
          and flush the restore rect, or the old cursor image stays on the
          panel as a ghost*/
        graph_free(x->cursor.saved);
        x->cursor.saved = NULL;
    }
    else {
        x_get_cursor_rect(x, &r, false);
        dirty[dirty_num++] = r;
        refresh_cursor(x);
    }

    /*rects of an earlier skipped flush: their composite only exists in the
      back buffer, so this flush re-declares them too*/
    for(uint32_t i = 0; i < display->cursor_pending_num; i++)
        dirty[dirty_num++] = display->cursor_pending[i];

    display_set_dirty(&display->display, dirty, dirty_num);
    if(display_flush(&display->display, false) != 0) {
        /*device busy: nothing was synced or pushed. The composite stays in
          the back buffer; keep every declared rect pending for the next
          flush and leave cursor_task set so the frame path redraws.*/
        for(uint32_t i = 0; i < dirty_num; i++)
            display->cursor_pending[i] = dirty[i];
        display->cursor_pending_num = (uint8_t)dirty_num;
        return false;
    }
    /*the sync covered all pending rects, so they are repaired on the fb*/
    display->cursor_pending_num = 0;
    return true;
}

#define X_WAIT_READY_MAX 4

void x_repaint(x_t* x, uint32_t display_index) {
    x_display_t* display = &x->displays[display_index];
    grect_t dirty_rects[X_REPAINT_DIRTY_MAX];
    uint32_t dirty_num = 0;
    bool cursor_hidden = false;
    bool cursor_refreshed = false;
    bool desktop_retry = false;
    bool paint_retry = false;
    grect_t cursor_old_rect;
    grect_t cursor_new_rect;

    if(display->g == NULL || !display->need_repaint)
        return;

    /*no busy gate here: compositing lands in the off-screen back buffer
      (cache_g), never in the fb shm the daemon is pushing. the presentation
      gate lives in display_flush, which waits for busy before the
      cache_g->fb sync and the push. holding the whole step back on busy
      starved compositing whenever the daemon was saturated (drag-time
      cursor pushes), dropping the content frame rate to a fraction of the
      step rate.*/

    x_motion_tick(x, display_index);
    if(!all_win_ready(x)) {
        /*wait a few frames only: a client stuck before its first update
          must not freeze the whole display*/
        if(display->wait_ready < X_WAIT_READY_MAX) {
            display->wait_ready++;
            return;
        }
    }
    display->wait_ready = 0;
    /* A cached move may only erase the old footprint if it still owns
       that footprint. Any new overlap or concurrent structural change
       takes the regular bottom-to-top rebuild instead. */
    xwin_t* moving=NULL;
    for(xwin_t* w=x->win_head; w; w=w->next) {
        if(!w->move_pending || !w->xinfo || w->xinfo->display_index!=display_index) continue;
        bool safe=!display->dirty && !x_transition_active() && !overview_active(display_index) &&
            !x->current.win_drag && !x->current.drag_band_valid && !w->off_space &&
            w->xinfo->visible && w->ready && w->backdrop && w->backdrop_valid &&
            w->backdrop_rect.w==w->xinfo->winr.w && w->backdrop_rect.h==w->xinfo->winr.h &&
            rect_contains(&w->backdrop_visible,&w->backdrop_rect);
        for(xwin_t* a=w->next;safe && a;a=a->next)
            if(a->xinfo && !a->off_space && a->xinfo->visible &&
                    a->xinfo->display_index==display_index &&
                    (rect_overlap_or_touch(&w->backdrop_rect,&a->xinfo->winr) ||
                     rect_overlap_or_touch(&w->xinfo->winr,&a->xinfo->winr))) safe=false;
        if(!safe || moving) {
            x_dirty(x,display_index);
            w->move_pending=false;
        } else moving=w;
    }
    x_prepare_repaint(x, display_index);
    if(moving && display->dirty) {
        moving->move_pending=false;
        moving=NULL;
    }

    /*the frame must reach the panel whole, so hold the ENTIRE step back while
      any window that owes a repaint is still mid-frame, then composite and
      flush once. Compositing the ready windows now and a deferred one on a
      later flush is what shows a multi-window frame drawing in piece by piece.
      A full rebuild paints the desktop over everything, so it checks every
      visible window (skipping a mid-frame one there would leave a hole); an
      incremental step only checks the dirty ones. Bounded by the same budget
      all_win_ready uses, and win_src_stable bounds the wait per window, so one
      stuck client cannot freeze the display - after the budget the frame
      proceeds with whatever is stable. Deferring here, before anything is
      composited, loses no work: a window's dirty flags are only cleared inside
      draw_win, so the held windows are still owed next step.*/
    uint64_t full_start=display->dirty ? x_now_us() : 0;
    bool changed=display->dirty || x->current.drag_band_valid;
    {
        bool painting = false;
        xwin_t* w = x->win_head;
        while(w != NULL) {
            if(!x_motion_owns(w) && w->ready && w->xinfo != NULL && !w->off_space && w->xinfo->visible &&
                    w->xinfo->display_index == display_index &&
                    (display->dirty || w->dirty || w->frame_dirty)) {
                changed=true;
                if(!win_src_stable(x,w)) {
                    painting=true;
                    break;
                }
            }
            w = w->next;
        }
        /*hold the whole step until win_src_stable's own X_PAINT_TIMEOUT_MS
          would release the pending window, so that window is composited into
          THIS frame instead of the pre-pass giving up and degrading to a
          partial flush (the "windows/regions appear in sequence" artifact).
          The budget has to be wall-clock, not a fixed step count: at fps 60
          the old X_WAIT_READY_MAX=4 steps (~66ms) expired before the 100ms
          paint timeout, so an fps_async client that painted for more than
          ~66ms split its frame across two flushes. Deriving it from the
          configured fps makes the hold always span X_PAINT_TIMEOUT_MS (+1 step
          of margin) whatever the cadence; win_src_stable still bounds the real
          wait per window, so a stuck client cannot freeze the display. Only a
          genuinely slow single paint is held - a client that publishes each
          frame sets update_requested, win_src_stable returns true at once and
          the pre-pass never engages.*/
        if(painting) {
            display->paint_wait++;
            return;
        }
    }
    display->paint_wait = 0;

    display->need_repaint = false;
    bool do_flush = false;

    if(display->cursor_task || x->mouse_state.busy) {
        display->cursor_task = false;
        do_flush = true;
    }	

    if(x->current_display == display_index) {
        if((x->show_cursor || x->mouse_state.busy) && !x_is_hide_cursor_on_win(x)) {
            x_get_cursor_rect(x, &cursor_old_rect, true);
            hide_cursor(x);
            cursor_hidden = true;
        }
        else if(x->cursor.saved != NULL) {
            /*the pointer was just turned off (touch input) or moved onto a
              hide-cursor window and the fast path could not erase it: the
              last-drawn cursor still sits in the scan-out buffer and the
              refresh below will not run, so restore the scene under it once
              here or it stays on the panel as a ghost*/
            x_get_cursor_rect(x, &cursor_old_rect, true);
            hide_cursor(x);
            graph_free(x->cursor.saved);
            x->cursor.saved = NULL;
            cursor_hidden = true;
            do_flush = true;
        }
    }

    if(overview_draw(x,display_index)) {
        display->frame_kind=FPS_OVERVIEW;
        x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &display->desktop_rect);
        do_flush=true;
        goto cursor_pass;
    }

    if(moving) {
        grect_t r=moving->backdrop_rect;
        x_blit(X_BACKDROP,moving->backdrop,0,0,r.w,r.h,display->g,r.x,r.y,r.w,r.h);
        x_repaint_add_dirty(display->g,dirty_rects,&dirty_num,&r);
        moving->backdrop_valid=false;
        moving->shadow_valid=false;
        display->frame_kind=FPS_MOVE;
        do_flush=true;
    }
    grect_t motion_damage;
    x_slide_erase(x, display_index, changed);
    if(x_motion_erase(x, display_index, &motion_damage)) {
        x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &motion_damage);
        do_flush = true;
    }

    /*erase the last drag outline by putting the saved scene band back; a
      full repaint rewrites that area anyway, so there the stale band is
      just dropped. Either way the outline is off the screen after this.*/
    if(x->current.drag_band_valid && x->current.drag_display == display_index) {
        if(!display->dirty) {
            graph_blt(x->current.drag_band, 0, 0,
                    x->current.drag_rect.w, x->current.drag_rect.h,
                    display->g, x->current.drag_rect.x, x->current.drag_rect.y,
                    x->current.drag_rect.w, x->current.drag_rect.h);
            x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &x->current.drag_rect);
            do_flush = true;
        }
        x->current.drag_band_valid = false;
    }

    if(display->dirty) {
        /* skip desktop drawing if fully covered by an opaque window
           (e.g. fullscreen window on top) */
        if(!covered_by_opaque_win(x, NULL, display_index, &display->desktop_rect)) {
            if(draw_desktop(x, display_index) == 0) {
                x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &display->desktop_rect);
                do_flush = true;
            }
            else {
                /*the xwm refused the draw: nothing was painted, so keep the
                  display dirty and retry next frame instead of flushing an
                  untouched (or worse, fallback-filled) scan-out region*/
                desktop_retry = true;
            }
        }
    }

    xwin_t* win = x->win_head;
    while(win != NULL) {
        /* Only acknowledge a publication accepted by x_poll_updates.
           A resize can publish its first frame while the desktop below
           is being drawn. Acknowledging that late frame here would lose
           it without setting ready or updating the WM handoff id.
           The motion path already commits inside x_accept_update. */
        if(!x_motion_owns(win) && win->ready &&
                !win->off_space && win->xinfo->visible &&
                win->xinfo->display_index == display_index) {
            if(display->dirty) {
                win->dirty = true;
                win->shadow_valid = false; //the bands must be blended fresh
            }

            if(win->dirty || win->frame_dirty) {
                /* fully covered by an opaque window above: the covering
                   window paints over it later in this bottom-to-top pass,
                   so drawing it would be pure waste */
                if(win != x->current.win_drag &&
                                covered_by_opaque_win(x, win, display_index, &win->xinfo->winr)) {
                    win->dirty = false;
                    win->frame_dirty = false;
                    /*its area gets overwritten by the covering window, so
                      whatever shadow sat there is gone*/
                    win->shadow_valid = false;
                    win->backdrop_valid = false;
                    /*the published frame is not going on screen, so hand the
                      buffer back now instead of leaving the client parked (or
                      locked out of its handoff buffer) until the accept
                      timeout. When the window is uncovered the rebuild reads
                      whatever is in the buffer then.*/
                    if(win->accept_ms) x_update_commit(x, win);
                }
                else if(!display->dirty && !win_src_stable(x, win)) {
                    /*mid-frame, and nothing below it changed: the scan-out still
                      holds the picture the last composite put there, so leave
                      the window alone (dirty stays set) and take its frame on a
                      later step instead of compositing half-drawn pixels*/
                    paint_retry = true;
                }
                else {
                    grect_t win_dirty;
                    uint64_t client_start=x_now_us();
                    if(draw_win(display->g, x, win, &win_dirty) == 0) {
                        if(win->xinfo->style & XWIN_STYLE_FROST) display->frame_kind=FPS_GLASS;
                        /*the refresh repairs whatever this fresh repaint
                          wiped of the translucent parts of the windows
                          above: shadow bands, and for rounded frames the
                          corner squares - so it is needed even with the
                          shadow off whenever the theme cuts corners. The
                          function itself early-returns when the theme has
                          neither.*/
                        uint32_t parts=win->damage_used?win->damage.count:1;
                        for(uint32_t i=0;i<parts;i++){
                            grect_t d=win_dirty;
                            if(win->damage_used){
                                d=win->damage.rects[i];
                                d.x+=win->xinfo->wsr.x;
                                d.y+=win->xinfo->wsr.y;
                            }
                            if(!display->dirty && win!=moving)
                                refresh_shadows_above(x, win, &d);
                            x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &d);
                        }
                        do_flush = true;
                    }
                    x_phase(PH_CLIENT,client_start);
                    /*draw_win is the last reader of the published buffer - it
                      also handed it to xwm for the decorations - so the painter
                      may have it back now, and not a moment earlier*/
                    if(win->accept_ms) x_update_commit(x, win);
                }
            }
        }
        win = win->next;
    }

    if(full_start) x_phase(PH_FULL,full_start);
    uint64_t anim_start=x_now_us();
    if(x_motion_draw(x, display_index, &motion_damage, changed) ||
            x_slide_draw(x, display_index, &motion_damage)) {
        x_phase(PH_ANIM,anim_start);
        x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &motion_damage);
        do_flush = true;
    }

    /*draw the drag frame as an overlay: save the scene band under the new
      outline rect, then let the xwm draw the outline into it. Only the
      old and new outline rects get flushed, so a drag step costs two band
      blits plus a small push instead of a whole-display repaint.*/
    if(x->current.win_drag != NULL && x->current.drag_state != 0 &&
            x->current.win_drag->xinfo->display_index == display_index) {
        grect_t r;
        get_drag_frame_rect(x, &r);
        /*the xwm draws the outline frameW pixels OUTSIDE the given rect
          (graph_frame at r inflated by frameW), so the band and the dirty
          region have to cover the inflated outline, or that outer ring is
          never restored and the frame trails*/
        int32_t wd = x->config.xwm_theme.frameW;
        if(wd <= 0)
            wd = 2;
        r.x -= wd;
        r.y -= wd;
        r.w += wd * 2;
        r.h += wd * 2;
        if(rect_clip_to_graph(display->g, &r) && r.w > 0 && r.h > 0) {
            if(x->current.drag_band == NULL ||
                    x->current.drag_band->w != r.w ||
                    x->current.drag_band->h != r.h) {
                if(x->current.drag_band != NULL)
                    graph_free(x->current.drag_band);
                x->current.drag_band = graph_new_shm(r.w, r.h);
            }
            if(x->current.drag_band != NULL) {
                graph_blt(display->g, r.x, r.y, r.w, r.h,
                        x->current.drag_band, 0, 0, r.w, r.h);
                x->current.drag_rect = r;
                x->current.drag_display = display_index;
                x->current.drag_band_valid = true;
                draw_drag_frame(x, display_index);
                x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &r);
                do_flush = true;
            }
        }
    }
    else if(x->current.drag_band != NULL &&
            x->current.drag_display == display_index) {
        /*the drag ended; the erase above already restored the scene*/
        graph_free(x->current.drag_band);
        x->current.drag_band = NULL;
        x->current.drag_band_valid = false;
    }

    if(dirty_num && !display->frame_kind) display->frame_kind=FPS_COMPOSE;
    if(display_index==x->current_display) pinyin_draw(x,display->g);
cursor_pass:
    if(x->current_display == display_index) {
        if(x->show_cursor || x->mouse_state.busy) {
            if(!x_is_hide_cursor_on_win(x)) {
                x_get_cursor_rect(x, &cursor_new_rect, false);
                refresh_cursor(x);
                cursor_refreshed = true;
            }
        }
    }

    if(cursor_hidden) {
        x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &cursor_old_rect);
    }
    if(cursor_refreshed) {
        x_repaint_add_dirty(display->g, dirty_rects, &dirty_num, &cursor_new_rect);
    }

    /*dirty rects of a cursor fast-path flush that was skipped (device busy):
      their composite sits in the back buffer but never reached the
      framebuffer. Re-declare them here so this frame's blocking flush
      repairs the panel - and only clear them now, under the lock, because
      the frame's pending flush is guaranteed to consume them. A fast path
      that runs between this point and the flush landing re-sets them if its
      own flush is skipped again.*/
    if(display->cursor_pending_num > 0) {
        for(uint32_t i = 0; i < display->cursor_pending_num; i++)
            x_repaint_add_dirty(display->g, dirty_rects, &dirty_num,
                    &display->cursor_pending[i]);
        display->cursor_pending_num = 0;
        do_flush = true;
    }

    display->dirty = desktop_retry;
    /*a window skipped because its painter was mid-frame still owes its picture*/
    if(paint_retry)
        display->need_repaint = true;
    if(do_flush && dirty_num > 0) {
        /*tell the fb daemon what changed so it only pushes those areas to
          the scan-out buffer instead of the whole frame*/
        grect_t display_dirty[DISPLAY_DIRTY_MAX];
        uint32_t display_num = pack_dirty_rects(dirty_rects, dirty_num, display_dirty, DISPLAY_DIRTY_MAX);
        display_set_dirty(&display->display, display_dirty, display_num);
        /*the ctrl dirty list is a single slot owned by this frame until the
          flush lands: between this write and the flush completion the input
          handler's fast cursor flush must stay out of it (and out of the
          scan-out buffer), or the daemon would push the cursor rects
          instead of the frame rects - the erased drag outline then never
          reaches the panel and trails*/
        display->flush_inflight = true;
        /*defer the flush IPC until after the server lock is released to
          keep the locked compositing section as tight as possible*/
        display->pending_flush = true;
    }
}
