#include "xoverview.h"
#include "xpinyin.h"
#include <ewoksys/posix_ipc.h>
/*window list management, focus handling, client events and the
  workspace accept/dirty bookkeeping of the x server*/
#include <stdlib.h>
#include <string.h>
#include <sys/shm.h>
#include <ewoksys/vfs.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include "xwin.h"
#include "xmotion.h"
#include "xdamage.h"

/*how long a published frame may sit unconsumed before its client is let go
  anyway. Normally one step: x_poll_updates accepts, x_repaint composites
  from the very same buffer and commits. This only fires when the frame never
  reached the compositor at all - the display stuck busy, the window covered,
  its display inactive - and in every one of those the content is not on
  screen anyway, so dropping the claim costs a frame, not a picture. Without
  it a blocking client stays parked in proc_block_by and an fps_async client
  stays locked out of its handoff buffer for as long as the condition lasts.*/
#define X_ACCEPT_TIMEOUT_MS 200

static void remove_win(x_t* x, xwin_t* win) {
    xwin_t* prev = win->prev;
    while(prev != NULL) {
        prev = prev->prev;
    }

    if(win->prev != NULL)
        win->prev->next = win->next;
    if(win->next != NULL)
        win->next->prev = win->prev;
    if(x->win_tail == win)
        x->win_tail = win->prev;
    if(x->win_head == win)
        x->win_head = win->next;
    win->next = win->prev = NULL;

    if(win->xinfo != NULL)
        x_dirty(x, win->xinfo->display_index);
    else
        x_dirty(x, -1);
}

void x_quit(int from_pid) {
    xevent_remove(from_pid);
}

void x_get_event(int from_pid, proto_t* out) {
    xevent_t evt;
    if(!xevent_pop(from_pid, &evt)) {
        PF->addi(out, -1);
        return;
    }
    PF->addi(out, 0)->add(out, &evt, sizeof(xevent_t));
}

void x_get_event_node(int from_pid, proto_t* out) {
    PF->addi(out, xevent_get_node(from_pid));
}

void x_push_event(x_t* x, xwin_t* win, xevent_t* e) {
    (void)x;
    if(win == NULL || win->from_pid <= 0 || win->xinfo == NULL)
        return;
    e->win = win->xinfo->win;
    xevent_push(win->from_pid, e);
    uint32_t evt_node = xevent_get_node(win->from_pid);
    if(evt_node != 0)
        vfs_wakeup(evt_node, VFS_EVT_RD);
}

void hide_win(x_t* x, xwin_t* win) {
    x->im_state.win_xim_actived = false;
    if(win == NULL)
        return;

    xevent_t e;
    e.type = XEVT_WIN;
    e.value.window.event = XEVT_WIN_VISIBLE;
    e.value.window.v0 = 0;
    x_push_event(x, win, &e);
}

void show_win(x_t* x, xwin_t* win) {
    if(win == NULL)
        return;

    x->im_state.win_xim_actived = true;
    xevent_t e;
    e.type = XEVT_WIN;
    e.value.window.event = XEVT_WIN_VISIBLE;
    e.value.window.v0 = 1;
    x_push_event(x, win, &e);
}

void x_unfocus(x_t* x) {
    pinyin_cancel(x);
    if(x->win_focus == NULL)
        return;

    hide_win(x, x->im_state.win_xim);
    /*no focused window means no input session: a later keyboard unplug
      must not pop the XIM over the desktop*/
    x->im_state.xim_wanted = false;
    xevent_t e;
    e.type = XEVT_WIN;
    e.value.window.event = XEVT_WIN_UNFOCUS;
    x->win_focus->xinfo->focused = false;
    x->win_focus->frame_dirty = true;
    x->win_focus->frame_full = true; //focus recolours the decoration: full redraw
    /*the frame recolours: its translucent corners/shadow have to be
      blended again over what is below them*/
    x->win_focus->shadow_valid = false;
    /*a translucent window can only re-blend over a fresh background: an
      incremental pass would stack its shadow on the old blend*/
    if(x->win_focus->xinfo->alpha)
        x_dirty(x, x->win_focus->xinfo->display_index);
    x_push_event(x, x->win_focus, &e);

    proc_priority(x->win_focus->from_pid, x->config.bg_proc_priority);
    x->win_focus = NULL;
}

void try_focus(x_t* x, xwin_t* win) {
    if(x->win_focus == win || win->off_space || win->xinfo == NULL)
        return;
    if((win->xinfo->style & XWIN_STYLE_NO_FOCUS) == 0 && 
            (win->xinfo->style & XWIN_STYLE_LAZY) == 0) {
        x_unfocus(x);
        xevent_t e;
        e.type = XEVT_WIN;
        e.value.window.event = XEVT_WIN_FOCUS;
        win->xinfo->focused = true;
        win->frame_dirty = true;
        win->frame_full = true; //focus recolours the decoration: full redraw
        win->shadow_valid = false; /*recoloured frame, see x_unfocus*/
        if(win->xinfo->alpha)
            x_dirty(x, win->xinfo->display_index); /*see x_unfocus*/
        x_push_event(x, win, &e);
        x->win_focus = win;

        proc_priority(x->win_focus->from_pid, 0);
    }
}

bool x_notify_bar(x_t* x, int action) {
    for(xwin_t* w=x->win_head; w; w=w->next) {
        if(!w->xinfo || !(w->xinfo->style & XWIN_STYLE_SYSBOTTOM) ||
                strcmp(w->xinfo->title, "statusbar") != 0)
            continue;
        xevent_t e = {0};
        e.type = XEVT_IM;
        e.state = XIM_STATE_PRESS;
        e.value.im.value = action;
        e.value.im.key_code = x->active_space;
        x_push_event(x, w, &e);
        return true;
    }
    return false;
}

static bool pinned(xwin_t* win) {
    if(!win || !win->xinfo) return false;
    unsigned style = win->xinfo->style;
    return (style & (XWIN_STYLE_SYSBOTTOM | XWIN_STYLE_LAUNCHER | XWIN_STYLE_XIM)) ||
           ((style & (XWIN_STYLE_LAZY | XWIN_STYLE_NO_FOCUS)) ==
                     (XWIN_STYLE_LAZY | XWIN_STYLE_NO_FOCUS));
}

/* A single transaction updates group membership, the input target and
   compositor visibility, even for moves between two inactive spaces. */
static void place(x_t* x, xwin_t* group, int space, bool activate) {
    if(space < 0 || space >= X_SPACE_COUNT ||
            strcmp(x->config.theme.name, "misawm") || x->current.win_drag ||
            x->current.mt_grab)
        return;
    bool switching = activate && space != x->active_space;
    xwin_t* focus = x->win_focus;
    bool lose_focus = switching || (group && focus && group->from_main_pid == focus->from_main_pid &&
            space != x->active_space);
    if(lose_focus) x_unfocus(x);
    x_motion_cancel(x);
    if(switching) {
        x_slide_begin(x, space > x->active_space);
        x->active_space = space;
    }
    x->current.popup_grab = x->current.mouse_grab = NULL;
    x->im_state.down_win_fd = -1;
    for(xwin_t* w=x->win_head; w; w=w->next) {
        if(group && w->from_main_pid == group->from_main_pid &&
                w->from_main_pid_uuid == group->from_main_pid_uuid)
            w->space = space;
        w->off_space = !pinned(w) && w->space != x->active_space;
        w->shadow_valid = w->backdrop_valid = false;
        if(w->off_space && w->accept_ms)
            x_update_commit(x, w);
        if(!w->off_space && w->xinfo && w->xinfo->visible)
            w->frame_full = w->frame_dirty = true;
    }
    if(activate && group) {
        if(group->xinfo->visible) xwin_top(x, group);
        else {
            xevent_t e = {0};
            e.type = XEVT_WIN;
            e.value.window.event = XEVT_WIN_VISIBLE;
            e.value.window.v0 = 1;
            x_push_event(x, group, &e);
        }
    }
    if(!x->win_focus) {
        xwin_t* next = get_top_focus_win(x, false);
        if(next) try_focus(x, next);
    }
    x->win_last = get_top_focus_win(x, true);
    x_dirty(x, -1);
    if(switching) x_notify_bar(x, X_BAR_SPACE);
}

void x_place_window(x_t* x, xwin_t* win, int space, bool activate) {
    if(win && win->xinfo && !pinned(win))
        place(x, win, space, activate);
}

void x_switch_space(x_t* x, int space, bool move) {
    if(space == x->active_space) return;
    if(move) x_place_window(x, x->win_focus, space, true);
    else place(x, NULL, space, true);
}

void push_win(x_t* x, xwin_t* win) {
    if(win->xinfo == NULL) { //xinfo not ready, just add to head
        if(x->win_head != NULL) {
            x->win_head->prev = win;
            win->next = x->win_head;
            x->win_head = win;
        }
        else {
            x->win_tail = x->win_head = win;
        }
        return;
    }

    /*new stacking position: what sits below the translucent corners and
      shadow bands changed, they have to be blended again*/
    win->shadow_valid = false;
    /*for a translucent window the whole picture sits blended over what was
      below: a new stack needs a fresh background to re-blend on*/
    if(win->xinfo != NULL && win->xinfo->alpha)
        x_dirty(x, win->xinfo->display_index);

    if((win->xinfo->style & XWIN_STYLE_SYSBOTTOM) != 0) { //push head if sysbottom style
        if(x->win_head != NULL) {
            x->win_head->prev = win;
            win->next = x->win_head;
            x->win_head = win;
        }
        else {
            x->win_tail = x->win_head = win;
        }
    }
    else if((win->xinfo->style & XWIN_STYLE_SYSTOP) != 0) { //push tail if systop style
        if(x->win_tail != NULL) {
            x->win_tail->next = win;
            win->prev = x->win_tail;
            x->win_tail = win;
        }
        else {
            x->win_tail = x->win_head = win;
        }
    }
    else { 
        xwin_t* win_top = x->win_tail;
        xwin_t* win_systop = NULL;
        while(win_top != NULL) {
            if(win_top->xinfo == NULL) {
                win_top = win_top->prev;
                continue;
            }
            if((win_top->xinfo->style & XWIN_STYLE_SYSTOP) == 0)
                break;
            win_systop = win_top;
            win_top = win_top->prev;
        }

        if(win_top != NULL) {
            win->next = win_top->next;
            if(win_top->next != NULL)
                win_top->next->prev = win;
            else 
                x->win_tail = win;

            win_top->next = win;
            win->prev = win_top;
        }
        else {
            x->win_head = win;
            if(win_systop != NULL)  {
                if(win_systop->prev != NULL)
                    win_systop->prev->next = win;

                win->prev = win_systop->prev;
                win_systop->prev = win;
                win->next = win_systop;
            }
            else {
                x->win_tail = win;
            }
        }
    }
    if(win->xinfo != NULL && win->xinfo->visible)
        try_focus(x, win);
}

xwin_t* get_top_focus_win(x_t* x, bool skip_launcher) {
    xwin_t* ret = x->win_tail; 
    while(ret != NULL) {
        if(!ret->off_space && ret->xinfo != NULL && ret->xinfo->visible &&
                (ret->xinfo->style & XWIN_STYLE_NO_FOCUS) == 0 &&
                (!skip_launcher || ret != x->win_launcher))
            return ret;
        ret = ret->prev;
    }
    return NULL;
}

xwin_t* get_next_focus_win(x_t* x, bool skip_launcher) {
    xwin_t* ret = x->win_head;
    while(ret != NULL) {
        if(!ret->off_space && ret->xinfo != NULL && ret->xinfo->visible &&
                (ret->xinfo->style & XWIN_STYLE_NO_FOCUS) == 0 &&
                (!skip_launcher || ret != x->win_launcher))
            return ret;
        ret = ret->next;
    }
    return NULL;
}

void x_del_win(x_t* x, xwin_t* win) {
    if(x_motion_owns(win)) x_motion_cancel(x);
    if(win == x->win_focus) {
        hide_win(x, x->im_state.win_xim);
        x->im_state.xim_wanted = false; /*the input session died with its window*/
    }

    /*a painter thread may be parked in proc_block_by(xinfo->win) waiting
      for the step poll to snapshot it. The window is going away and its
      ws_g is about to be freed, so release the handshake first: clear
      the flag and wake the exact thread, otherwise it blocks forever on
      a token nobody will ever fire again. Must happen before graph_free
      below and before shmdt(win->xinfo) at the end.*/
    x_update_release(x, win);

    x_release_canvases(x, win->xinfo != NULL ? win->xinfo->win : 0, NULL, 0);
    remove_win(x, win);
    if(win == x->current.win_drag) {
        x->current.win_drag = NULL;
        x->current.drag_state = 0;
        x->current.pos_delta.x = 0;
        x->current.pos_delta.y = 0;
    }
    if(win == x->current.mouse_grab)
        x->current.mouse_grab = NULL;
    if(win == x->current.popup_grab)
        x->current.popup_grab = NULL;
    if(win == x->current.mt_grab)
        x->current.mt_grab = NULL;
    if(win == x->im_state.win_xim) {
        x->im_state.win_xim = NULL;
        x->im_state.win_xim_actived = false;
        x->im_state.xim_wanted = false;
    }
    if(x->im_state.down_win_fd == win->fd)
        x->im_state.down_win_fd = -1;
    if(win == x->win_launcher)
        x->win_launcher = NULL;
    if(win == x->win_last)
        x->win_last = NULL;

    if(win->ws_g != NULL) {
        x_free_canvas(x, win->ws_g);
        win->ws_g = NULL;
    }
    if(win->ws_g2 != NULL) {
        x_free_canvas(x, win->ws_g2);
        win->ws_g2 = NULL;
    }
    if(win->frame_g != NULL) {
        x_free_canvas(x, win->frame_g);
        win->frame_g = NULL;
    }
    if(win->backdrop != NULL) {
        x_free_canvas(x, win->backdrop);
        win->backdrop = NULL;
    }
    if(win->xinfo != NULL) {
        win->xinfo->ws_g_shm_id = -1;
        win->xinfo->ws_g2_shm_id = -1;
        win->xinfo->ws_g_buffer_shm_id = -1;
        win->xinfo->frame_g_shm_id = -1;
    }
    
    shmdt(win->xinfo);
    if(win == x->win_focus) {
        pinyin_cancel(x);
        x->win_focus = NULL;
    }
    free(win->frost_coverage.bytes);
    free(win);
    win = get_top_focus_win(x, false);
    x->win_last = get_top_focus_win(x, true);

    if(win != NULL) {
        try_focus(x, win);
    }
}

xwin_t* x_get_win(x_t* x, int fd, int from_pid) {
    xwin_t* win = x->win_head;
    while(win != NULL) {
        if((win->fd == fd || fd < 0) && 
                win->from_main_pid == proc_getpid(from_pid)) {
            if(proc_check_uuid(win->from_main_pid, win->from_main_pid_uuid) == win->from_main_pid_uuid)
                return win;
            else {
                win->from_pid = -1;
                win->from_main_pid = -1;
                win->from_main_pid_uuid = 0;
            }
        }
        win = win->next;
    }
    return NULL;
}

bool has_win_by_main_pid(x_t* x, int main_pid) {
    xwin_t* win = x->win_head;
    while(win != NULL) {
        if(win->from_main_pid == main_pid)
            return true;
        win = win->next;
    }
    return false;
}

xwin_t* x_get_win_by_name(x_t* x, const char* name, int caller) {
    xwin_t* win = x->win_head;
    while(win != NULL) {
        if(win->xinfo && win->xinfo->is_main && !strcmp(win->xinfo->name, name)) {
            if(win->xinfo->style & XWIN_STYLE_SPACE_POPUP) {
                // A hidden session popup rebinds to the current desktop on show.
                procinfo_t owner, requester;
                if((!win->off_space || !win->xinfo->visible) &&
                        proc_info(win->from_main_pid, &owner)==0 &&
                        proc_info(caller, &requester)==0 && owner.uid==requester.uid)
                    return win;
            } else if(!win->off_space)
                return win;
        }
        win = win->next;
    }
    return NULL;
}

static void mark_dirty_confirm(x_t* x, xwin_t* win) {
    xwin_t* v = win->next;
    while(v != NULL) {
        if(v->dirty_mark) {
            v->dirty = true;
            v->dirty_mark = false;

            if(v != win && v->xinfo != NULL) {
                if(need_repaint_desktop(x, v)) {
                    /*an edge-to-edge alpha window above with a valid backdrop
                      snapshot can be re-blended in place over that snapshot
                      (see draw_win's alpha branch in xrender.c), and
                      refresh_shadows_above already re-captured the region
                      that just changed below it - so a whole-display rebuild
                      is not needed here either*/
                    if(!win_alpha_inplace_ok(v))
                        x_dirty(x, v->xinfo->display_index);
                }
                if(frame_cuts_ws(x, v) || v->xinfo->alpha || v->accept_ms) {
                    /*a window below v repainted, so what sits under v changed:
                      v's frosted backdrop is stale and its frame has to be built
                      again from scratch, not just re-cornered*/
                    v->frame_dirty = true;
                    v->frame_full = true;
                }
            }
        }
        v = v->next;
    }
}

/* An accepted, workspace-only update to a placed opaque client cannot
   affect the retained WM ring if it misses the curved corners. Use the
   same predicate for upward propagation and for the actual GPU copy.
   A lower redraw marks frame_full before either can narrow the damage. */
bool x_opaque_damage(x_t* x, xwin_t* win, grect_t* screen) {
    xinfo_t* info = win->xinfo;
    if(!info || info->display_index >= x->display_num || info->display_index >= DISP_MAX ||
            !win->accept_ms || !info->update_requested ||
            !info->ws_damage_valid || info->alpha || win->frame_full ||
            win->move_pending || !win->shadow_valid || !win->frame_g ||
            !x->xwm_retained_decorations ||
            win_bg_effect_active(x, win) || x->displays[info->display_index].dirty ||
            memcmp(&win->shadow_rect, &info->winr, sizeof(grect_t)) ||
            strncmp(win->last_title, info->title, XWIN_TITLE_MAX) ||
            win->backdrop_drawn_generation != win->backdrop_generation)
        return false;
    graph_t* src = win_comp_src(win);
    grect_t ws = info->wsr, d = info->ws_damage;
    grect_t bounds = info->winr;
    if(ws.x < bounds.x || ws.y < bounds.y ||
            (int64_t)ws.x + ws.w > (int64_t)bounds.x + bounds.w ||
            (int64_t)ws.y + ws.h > (int64_t)bounds.y + bounds.h ||
            (int64_t)ws.x + ws.w > INT32_MAX || (int64_t)ws.y + ws.h > INT32_MAX ||
            !src || src->w != ws.w || src->h != ws.h ||
            win->frame_g->w != info->winr.w || win->frame_g->h != info->winr.h ||
            d.x < 0 || d.y < 0 || d.w <= 0 || d.h <= 0 ||
            d.w > ws.w || d.h > ws.h || d.x > ws.w-d.w || d.y > ws.h-d.h)
        return false;
    /* A strip can run from edge to edge provided the other axis
       excludes both corner squares. Keep the full path for edge cases. */
    int edge = x->config.xwm_theme.round;
    /* The top arc starts at winr.y, not wsr.y. A title bar can
       completely contain it. A rectangular ring draws no arcs. */
    if(frame_cuts_ws(x, win)) {
        if(edge<1)return false;
        for(uint32_t i=0;i<(win->damage.count?win->damage.count:1u);i++){
            grect_t r=win->damage.count?win->damage.rects[i]:d;
            if((r.x<edge || ws.w-r.x-r.w<edge) &&
                    ((int64_t)ws.y-bounds.y+r.y<edge || ws.h-r.y-r.h<edge))
                return false;
        }
    }
    d.x += ws.x;
    d.y += ws.y;
    *screen = d;
    return true;
}

static void mark_dirty(x_t* x, xwin_t* win) {
    if(win == NULL || x_motion_owns(win) ||
            !win->dirty ||
            win->xinfo == NULL ||
            !win->xinfo->visible) 
        return;

    grect_t interior;
    bool narrow = x_opaque_damage(x, win, &interior);
    xwin_t* win_next = win->next;
    xwin_t* top = win->next;
    while(top != NULL) {
        grect_t r;
        if(!x_motion_owns(top) && !top->off_space && top->xinfo != NULL && top->xinfo->visible &&
                top->xinfo->display_index == win->xinfo->display_index) {
            memcpy(&r, &top->xinfo->winr, sizeof(grect_t));

            grect_t *check_r;
            if(x->config.xwm_theme.frameAlpha || x->config.xwm_theme.shadow > 0)
                check_r = &win->xinfo->winr;
            else
                check_r = &win->xinfo->wsr;

            if(narrow) {
                if(win->damage.count){
                    bool touches=false;
                    for(uint32_t i=0;i<win->damage.count;i++){
                        grect_t piece=win->damage.rects[i];
                        piece.x+=win->xinfo->wsr.x;
                        piece.y+=win->xinfo->wsr.y;
                        if(grect_insect(&r,&piece)){touches=true;break;}
                    }
                    if(!touches){top=top->next;continue;}
                }
                check_r=&interior;
            }
            grect_insect(check_r, &r);
            if(r.w > 0 && r.h > 0)
                top->dirty_mark = true; //mark top win dirty temporary
            
            if(r.x == check_r->x &&
                    r.y == check_r->y &&
                    r.w == check_r->w &&
                    r.h == check_r->h) {
                if(!top->xinfo->alpha &&
                    !need_repaint_desktop(x, top) &&
                    !win_bg_effect_active(x, top)) {
                    /*fully hidden by an opaque workspace above: stop extending
                      upward here, but keep the dirty marks collected so far so
                      the covering window can repaint its frame ring if needed.*/
                    break;
                }
            }
        }
        top = top->next;
    }

    mark_dirty_confirm(x, win);
    if(win->dirty)
        mark_dirty(x, win_next);
}

void x_prepare_repaint(x_t* x, uint32_t display_index) {
    x_display_t* d = &x->displays[display_index];
    for(xwin_t* w = x->win_head; w != NULL; w = w->next) {
        if(x_motion_owns(w) || w->off_space || w->xinfo == NULL || !w->xinfo->visible ||
                w->xinfo->display_index != display_index)
            continue;
        if(w->frame_dirty)
            w->dirty = true;
        if(w->backdrop_valid && !w->move_pending) {
            grect_t visible = w->xinfo->winr;
            if(!rect_clip_to_graph(d->g, &visible) ||
                    memcmp(&w->backdrop_rect, &w->xinfo->winr, sizeof(grect_t)) != 0 ||
                    memcmp(&w->backdrop_visible, &visible, sizeof(visible)) != 0)
                w->backdrop_valid = false;
        }
        if(w->dirty && w->xinfo->alpha && !win_alpha_inplace_ok(w))
            x_dirty(x, display_index);
    }
    /*Include decoration-only changes in the overlap closure before checking
      painters. Captures during the pass can dirty exactly this closure.*/
    mark_dirty(x, x->win_head);
    for(xwin_t* w = x->win_head; w != NULL; w = w->next)
        if(w->dirty && w->xinfo != NULL && w->xinfo->display_index == display_index)
            mark_dirty(x, w);
}

void check_wins(x_t* x) {
    xwin_t* w = x->win_tail; 
    while(w != NULL) {
        xwin_t* p = w->prev;
        if(w->from_main_pid < 0 || proc_check_uuid(w->from_main_pid, w->from_main_pid_uuid) != w->from_main_pid_uuid) {
            /*the owner died without closing its fd: mirror the close path
              and drop its event pool + anonymous vfs node too, otherwise
              both leak on every crashed/killed client*/
            int main_pid = w->from_main_pid;
            x_del_win(x, w);
            if(main_pid >= 0 && !has_win_by_main_pid(x, main_pid))
                x_quit(main_pid);
        }
        w = p;
    }
}

void xwin_top(x_t* x, xwin_t* win) {
    if(win->off_space || win == x->win_focus)
        return;
    remove_win(x, win);
    push_win(x, win);
}

bool need_repaint_frame(x_t* x, xwin_t* win) {
    if(win_decoration_less(win) && !win->xinfo->alpha)
        return false;

    if(win_bg_effect_active(x, win))
        return true;
    /*edge-to-edge windows (maximized/fullscreen) have no translucent frame
      pixels blending with what is below them, so a desktop repaint does not
      invalidate their frame*/
    if(x->config.xwm_theme.frameAlpha && !win_edge_to_edge(win))
        return true;
    return false;
}

/*only paths that read the current display content back need a desktop redraw.
  themed alpha corners do not: the workspace stays opaque and the frame ring
  can be repainted on top by itself. shadow bands are handled separately by
  the compositor too, so shadow alone should not escalate into a whole-display
  repaint.*/
bool need_repaint_desktop(x_t* x, xwin_t* win) {
    if(win->xinfo->alpha)
        return true;
    if(win_decoration_less(win))
        return false;
    /*win_bg_effect_active, not a bare bgEffect test: xwm skips the blend for
      XWIN_STYLE_NO_BG_EFFECT windows (as does xrender.c), and most system
      apps set that style. Testing the theme alone made every unfocused one of
      them escalate into a whole-display rebuild instead of an incremental
      repaint.*/
    if(win_bg_effect_active(x, win))
        return true;
    return false;
}

static void win_dirty(x_t* x, xwin_t* win) {
    win->dirty = true;
    mark_dirty(x, win);
    if(win->dirty) {
        if(need_repaint_desktop(x, win)) {
            /*an alpha window that stays in place and has a clean backdrop
              snapshot can be re-blended over that snapshot instead of
              dragging the whole display (desktop + every window below) into
              a full rebuild on every present. draw_win's alpha branch does
              the actual restore + blend when it sees the same conditions.*/
            if(!win_alpha_inplace_ok(win))
                x_dirty(x, win->xinfo->display_index);
        }
        if(frame_cuts_ws(x, win) || win->xinfo->alpha)
            /*only this window's own content changed: the decoration ring stays
              valid, so leave frame_full clear and let draw_win take the
              corners-only path. frame_full is whatever an earlier structural
              change this frame already set.*/
            win->frame_dirty = true;
    }
    x_repaint_req(x, win->xinfo->display_index);
}

/*accept a published frame IN PLACE: the buffer the client rendered into is
  the compositor's source from here on, so there is no snapshot to take and
  the whole-frame copy the old x_update_copy did is simply gone. That is the
  whole point of this path - one full-frame move less per window per frame.

  It is safe because the client cannot be writing that buffer while we own
  it: a blocking painter is parked in proc_block_by until x_update_commit
  wakes it, and an fps_async client only starts its handoff copy once
  update_requested is back to 0, which the same commit does after the blit.
  What is left to do here is the bookkeeping - the window became ready, its
  content changed, and xwm has to be pointed at the canvas the compositor
  will actually read.*/
static void accept_damage(xwin_t* w) {
    xinfo_t *info=w->xinfo;
    uint32_t previous=w->damage.version;
    w->damage.count=w->damage.version=0;
    if(info->ws_damage_valid==X_DAMAGE_LIST &&
            !x_damage_read(info,&w->damage,previous,4096u-((uintptr_t)info&4095u))) {
        info->ws_damage_valid=0;
        w->frame_full=true;
    }
}

static void x_accept_update(x_t* x, xwin_t* win) {
    if(!win->accept_ms)accept_damage(win);
    graph_t* src = win_comp_src(win);
    if(src != NULL) {
        /*xwm blends decorations over the same pixels the compositor reads, so
          republish the id whenever the source moves (fps_async flips it onto
          the handoff buffer on the first present after a rebuild)*/
        win->xinfo->ws_g_buffer_shm_id = src->shm_id;
    }

    win->frost_mask_valid = false;
    win->frost_coverage.valid = false;
    win->ready = true;
    win->not_ready_ms = 0;
    win->repaint_req_ms = 0;
    if(overview_active(win->xinfo->display_index)) {
        if(!win->accept_ms) win->accept_ms=kernel_tic_ms(NULL);
        x_repaint_req(x,win->xinfo->display_index);
        return;
    }
    if(x_motion_owns(win)) {
        /* The overlay owns a snapshot, not the client surface. Publish
           the new front buffer on completion; no damage underneath. */
        win->frame_full = win->frame_dirty = win->dirty = true;
        x_update_commit(x, win);
        return;
    }
    if(win->off_space) {
        /* Keep the latest front buffer but never block an off-screen painter. */
        x_update_commit(x, win);
        return;
    }
    if(win->accept_ms == 0) {
        uint64_t now = kernel_tic_ms(0);
        win->accept_ms = (now == 0) ? 1 : now;
    }
    win_dirty(x, win);
}

/*hand the published buffer back to its client. Called once the compositor is
  done reading it (x_repaint, right after draw_win), or when the frame is not
  going on screen at all (covered window, accept timeout). Deliberately NOT
  called from x_poll_updates any more: releasing there would let the painter
  start the next frame into the very buffer this step is about to composite.

  - fps_async=0 (blocking): the painter is still parked, so clear the flag and
    wake the exact thread that published itself into update_pid.
  - fps_async=1: nobody is waiting, but the flag still has to be cleared AFTER
    the blit - the client copies onto the handoff buffer only when it sees
    update_requested==0, so clearing late is what keeps it off the buffer we
    were reading.*/
void x_update_commit(x_t* x, xwin_t* win) {
    (void)x;
    if(win == NULL || win->xinfo == NULL)
        return;

    win->accept_ms = 0;
    /* A dropped frame (timeout, overview or occlusion) was not used as
     * the history for a future partial update. Repair before narrowing. */
    win->damage.count=0;
    if(!win->xinfo->update_requested)
        return;
    if(!win->damage_applied){
        win->xinfo->ws_damage_valid=0;
        win->frame_full=true;
    }
    win->damage_applied=false;

    if(win->xinfo->fps_async) {
        __atomic_store_n(&win->xinfo->update_requested, 0, __ATOMIC_RELEASE);
        return;
    }

    int32_t pid = win->xinfo->update_pid;
    win->xinfo->update_pid = -1;
    __atomic_store_n(&win->xinfo->update_requested, 0, __ATOMIC_RELEASE);
    __sync_synchronize();
    if(pid >= 0)
        proc_wakeup_by(pid, win->xinfo->win);
    else if(pid < -1)
        px_signal(PX_PRESENT, (uint32_t)(-(int64_t)pid-2), PX_READ);
}

/*release a client that is parked on the shm UPDATE handshake without
  compositing it: the window is going away, is being rebuilt, or turned
  invisible. Clears the request flag and wakes the exact thread that
  published itself into update_pid, so xwin_repaint returns instead of
  blocking forever on a token nobody will ever fire again.*/
void x_update_release(x_t* x, xwin_t* win) {
    x_update_commit(x, win);
}

/*Abandon an accepted frame that never reached the compositor (its display
  stayed busy or is inactive - see X_ACCEPT_TIMEOUT_MS). Handing the buffer
  back is only half of it: from that moment the client may flip into ws_g2
  again at any time, so the compositor must stop reading it too. A full
  rebuild bypasses win_src_stable, so leaving win->dirty set here would let
  draw_win (and the DRAW_FRAME it hands xwm) sample that buffer while the
  client's next handoff copy is half done - a torn frame and garbled
  decorations. Drop the damage instead; the area keeps whatever the scan-out
  already holds, which is what it held before too since this frame never got
  there, and ask the client for the picture again so an idle one does not
  leave the window blank until its next spontaneous repaint.*/
static void x_accept_abandon(x_t* x, xwin_t* win) {
    win->dirty = false;
    win->frame_dirty = false;
    win->frame_full = false;
    x_update_commit(x, win);

    if(win->xinfo != NULL && win->xinfo->visible) {
        xevent_t ev;
        memset(&ev, 0, sizeof(xevent_t));
        ev.type = XEVT_WIN;
        ev.value.window.event = XEVT_WIN_REPAINT;
        x_push_event(x, win, &ev);
    }
}

/*runs once per step (under the server lock, before compositing): scans every
  window's shm handshake flag and accepts the frames that were published. This
  replaces the old XWIN_CNTL_UPDATE IPC path entirely - no vdevice dispatch, no
  file cache lookup, no fsinfo_t round-trip on the hot path - and it does not
  copy anything: the accepted buffer is composited as-is later in this step and
  handed back by x_update_commit. Clients that repaint faster than the server
  fps stay blocked (or stay locked out of their handoff buffer) until a step
  picks them up, which is exactly the throttling we want.*/
void x_poll_updates(x_t* x) {
    uint64_t now = kernel_tic_ms(0);
    xwin_t* win = x->win_head;
    while(win != NULL) {
        if(win->xinfo != NULL) {
            if(win->xinfo->update_requested) {
                /*the client published with a release barrier only; pair it here.
                  Without this acquire the load of front_index (which selects
                  ws_g2) and of the ws_g2 pixels themselves can be reordered
                  ahead of the flag on this core: the compositor then blits the
                  buffer graph_clear left empty, commits it as presented, and
                  the window stays blank forever - the client believes its frame
                  landed and an event-driven app never paints again.*/
                __sync_synchronize();
                if(win->xinfo->visible && win_comp_src(win) != NULL)
                    x_accept_update(x, win);
                else
                    x_update_commit(x, win); //nothing to show: don't hold it parked
            }

            /*an accepted frame that never reached the compositor still holds
              its client off the buffer; bound that (see x_accept_abandon)*/
            /* Acceptance reads the clock again and can be newer than
               this pass's timestamp. Never underflow a fresh frame. */
            if(win->accept_ms != 0 && now >= win->accept_ms &&
                    (now - win->accept_ms) >= X_ACCEPT_TIMEOUT_MS)
                x_accept_abandon(x, win);

            /*a visible window that never became ready is simply not on screen:
              the composite loop skips !ready windows. Its client may well think
              it already presented - an fps_async present skipped while the
              server still owned the handoff buffer is not re-issued by an
              event-driven app whose widget layer already consumed its dirty
              state, and ws_g2 (which win_comp_src picks) is still empty. Ask
              for the frame again; ws_g holds the complete picture, so even a
              client that redraws nothing on the event still flips it over.*/
            if(win->xinfo->visible && !win->ready) {
                if(win->not_ready_ms == 0)
                    win->not_ready_ms = (now == 0) ? 1 : now;
                else if((now - win->not_ready_ms) >= X_NOT_READY_TIMEOUT_MS &&
                        (win->repaint_req_ms == 0 ||
                        (now - win->repaint_req_ms) >= X_NOT_READY_TIMEOUT_MS)) {
                    win->repaint_req_ms = (now == 0) ? 1 : now;
                    xevent_t ev;
                    memset(&ev, 0, sizeof(xevent_t));
                    ev.type = XEVT_WIN;
                    ev.value.window.event = XEVT_WIN_REPAINT;
                    x_push_event(x, win, &ev);
                }
            }
            else if(win->not_ready_ms != 0) {
                win->not_ready_ms = 0;
                win->repaint_req_ms = 0;
            }
        }
        win = win->next;
    }
}

/* whether rect r is fully covered by the opaque workspace of one window
   above 'from' (from==NULL means checking against all windows). */
bool covered_by_opaque_win(x_t* x, xwin_t* from, uint32_t display_index, const grect_t* r) {
    xwin_t* top = (from == NULL) ? x->win_head : from->next;
    while(top != NULL) {
        if(top->ready && !top->off_space && !x_motion_owns(top) &&
                top->xinfo != NULL && top->xinfo->visible &&
                top->xinfo->display_index == display_index) {
            /*win_bg_effect_active, not a hand-rolled "focused || NO_BG_EFFECT":
              the two are the same only while the theme actually has a bg
              effect. With bgEffect == 0 (the ewokwm default) the old test
              still demanded a focused covering window, so occlusion culling
              silently never kicked in for ordinary unfocused ones.*/
            if(!top->xinfo->alpha &&
                    !need_repaint_desktop(x, top) &&
                    !win_bg_effect_active(x, top)) {
                /*an edge-to-edge window is opaque across its whole winr:
                  the title strip is solid decoration drawn by xwm, so it
                  covers just like the workspace does*/
                const grect_t* cover = win_edge_to_edge(top) ?
                        &top->xinfo->winr : &top->xinfo->wsr;
                if(rect_contains(cover, r))
                    return true;
            }
        }
        top = top->next;
    }
    return false;
}

/*Use the live bar and launcher bounds. Small floating widgets, prompts
  and status icons do not reserve a strip of the desktop.*/
grect_t x_work_area(x_t* x, int display) {
    graph_t* screen = x_display_graph(x, display);
    if(!screen)
        return (grect_t){0};
    grect_t full = {0, 0, screen->w, screen->h};
    if(strcmp(x->config.theme.name, "misawm") != 0)
        return full;
    int top = 0, bottom = full.h;
    for(xwin_t* w = x->win_head; w; w = w->next) {
        xinfo_t* info = w->xinfo;
        if(!info || !info->visible || info->display_index != (uint32_t)display)
            continue;
        grect_t r = info->wsr;
        if((info->style & (XWIN_STYLE_SYSBOTTOM | XWIN_STYLE_SYSTOP)) &&
                r.y == 0 && r.w == full.w && r.h < full.h/5 && r.h > top)
            top = r.h;
        if((info->style & XWIN_STYLE_LAUNCHER) &&
                r.y > full.h*2/3 && r.y < bottom)
            bottom = r.y;
    }
    return (grect_t){0, top, full.w, bottom-top};
}

bool x_snap_target(x_t* x, grect_t* target, bool* maximize) {
    xwin_t* win = x->current.win_drag;
    if(!win || !win->xinfo || x->current.drag_state != X_win_DRAG_MOVE ||
            strcmp(x->config.theme.name, "misawm") != 0 ||
            win->xinfo->state != XWIN_STATE_NORMAL ||
            (win->xinfo->style & (XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_RESIZE |
                XWIN_STYLE_NO_FRAME | XWIN_STYLE_PROMPT)) ||
            (!x->current.pos_delta.x && !x->current.pos_delta.y))
        return false;
    int display = win->xinfo->display_index;
    if((uint32_t)display != x->current_display)
        return false;
    graph_t* g = x_display_graph(x, display);
    if(!g)
        return false;
    int title = x->config.xwm_theme.titleH;
    int edge = title/2 + 4;
    int px = x->cursor.cpos.x, py = x->cursor.cpos.y;
    bool left = px <= edge, right = px >= g->w-edge;
    bool top = py <= edge, bottom = py >= g->h-edge;
    if(!left && !right && !top)
        return false;
    grect_t r = x_work_area(x, display);
    *maximize = !left && !right;
    if(!*maximize) {
        int gap = title/4;
        if(right) r.x += r.w/2;
        r.w /= 2;
        if(top || bottom) {
            if(bottom) r.y += r.h/2;
            r.h /= 2;
        }
        r.x += gap;
        r.y += gap;
        r.w -= 2*gap;
        r.h -= 2*gap;
        if(r.w < 5*title + 2*(int)x->config.xwm_theme.frameW ||
                r.h < 3*title + 2*(int)x->config.xwm_theme.frameW)
            return false;
    }
    *target = r;
    return true;
}
