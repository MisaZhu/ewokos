/*handlers for the X protocol requests: window geometry updates, frame
  areas, themes, desktop space and the IPC interplay with xwm*/
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/shm.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/vfs.h>
#include <ewoksys/klog.h>
#include <tinyjson/tinyjson.h>
#include <x/xwm.h>
#include "xwin_cmd.h"
#include "xwin.h"
#include "xmotion.h"
#include "xoverview.h"
#include "xinput.h" //get_mouse_owner
#include "xtheme.h"

static int x_update_frame_areas(x_t* x, xwin_t* win) {
    if(!check_xwm(x)) {
        win->frame_areas_valid = false;
        return -1;
    }

    if((win->xinfo->style & XWIN_STYLE_NO_TITLE) != 0) {
        /*no title, no buttons: there are no frame hit areas to describe, so an
          empty (zeroed) set is the correct content here. A NO_FRAME window
          that keeps its title still gets its title/close/min/max areas (its
          resize corner stays empty, see get_frame_areas).*/
        memset(&win->r_title, 0, sizeof(grect_t));
        memset(&win->r_close, 0, sizeof(grect_t));
        memset(&win->r_min, 0, sizeof(grect_t));
        memset(&win->r_max, 0, sizeof(grect_t));
        memset(&win->r_resize, 0, sizeof(grect_t));
        memset(&win->r_resize_left, 0, sizeof(grect_t));
        win->frame_areas_valid = true;
        return -1;
    }

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->add(&in, win->xinfo, sizeof(xinfo_t));
    int res = ipc_call(x->xwm_pid, XWM_CNTL_GET_FRAME_AREAS, &in, &out);
    PF->clear(&in);

    if(res == 0) {
        proto_read_to(&out, &win->r_title, sizeof(grect_t));
        proto_read_to(&out, &win->r_close, sizeof(grect_t));
        proto_read_to(&out, &win->r_min, sizeof(grect_t));
        proto_read_to(&out, &win->r_max, sizeof(grect_t));
        proto_read_to(&out, &win->r_resize, sizeof(grect_t));
        proto_read_to(&out, &win->r_resize_left, sizeof(grect_t));
        win->frame_areas_valid = true;
    }
    else {
        /*xwm refused: drop what is cached instead of keeping it. These are
          absolute screen rects derived from winr, and proto_read_to leaves its
          destination untouched on an empty reply - so the previous (smaller)
          frame's areas would survive a resize and the close/max/resize hit
          tests would land inside the workspace. Zeroed rects match nothing
          (check_in_rect needs w > 0); xwin_revalidate_geometry retries.*/
        memset(&win->r_title, 0, sizeof(grect_t));
        memset(&win->r_close, 0, sizeof(grect_t));
        memset(&win->r_min, 0, sizeof(grect_t));
        memset(&win->r_max, 0, sizeof(grect_t));
        memset(&win->r_resize, 0, sizeof(grect_t));
        memset(&win->r_resize_left, 0, sizeof(grect_t));
        win->frame_areas_valid = false;
        check_xwm(x); //refresh the liveness state
    }
    PF->clear(&out);
    return res;
}

void x_get_min_size(x_t* x, xwin_t* win, int *w, int* h) {
    *w = 100;
    *h = 100;

    if(!check_xwm(x))
        return;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->add(&in, win->xinfo, sizeof(xinfo_t));
    int res = ipc_call(x->xwm_pid, XWM_CNTL_GET_MIN_SIZE, &in, &out);
    PF->clear(&in);
    if(res == 0) { 
        *w = proto_read_int(&out);
        *h = proto_read_int(&out);
    }
    PF->clear(&out);
}

static int get_xwm_win_space(x_t* x, int style, int state, grect_t* rin, grect_t* rout) {
    memcpy(rout, rin, sizeof(grect_t));
    if(!check_xwm(x))
        return 0;

    proto_t in, out;
    PF->init(&out);
    PF->format(&in, "i,i,m", style, state, rin, sizeof(grect_t));

    int res = ipc_call(x->xwm_pid, XWM_CNTL_GET_WIN_SPACE, &in, &out);
    PF->clear(&in);
    if(res == 0)
        proto_read_to(&out, rout, sizeof(grect_t));
    else {
        /*xwm died or refused in flight: fall back to the undecorated
          geometry exactly like the no-xwm case instead of failing the
          whole update. A framed window cannot legitimately have
          winr == wsr, and xwin_revalidate_geometry uses exactly that
          tell to repair the window once xwm answers again. Failing
          here would be worse: xwin_open does not retry, so a window
          created in this moment would never get buffers at all*/
        check_xwm(x); //refresh the liveness state
    }
    PF->clear(&out);

    return 0;
}

/*winr comes from xwm and can go stale: the window may have been sized
  while xwm was down (the fallback then makes winr equal wsr), the theme
  may have changed since, or xwm may have been replaced. A framed window
  the theme decorates can never have winr == wsr, so that equality is the
  tell: fetch the geometry again and rebuild the frame buffer at the
  corrected size. The workspace buffer is untouched, the client does not
  notice any of this.

  Runs every step, not only when the xwm was replaced: get_xwm_win_space
  also falls back to winr == wsr when a single ipc_call is refused in
  flight, which is what a resize drag burst can provoke, and xwm then draws
  the title and buttons straight over the workspace. Both that and a refused
  GET_FRAME_AREAS (whose cached rects would otherwise keep describing the
  pre-resize frame) heal here on the next frame instead of sticking until
  the next theme change.

  Deliberately does NOT require win->ready: a window stuck !ready is exactly
  the one whose geometry has to be right before its first composite, and
  nothing reads frame_g while the compositor skips the window.*/
void xwin_revalidate_geometry(x_t* x, xwin_t* win) {
    if(win->xinfo == NULL)
        return;
    if(win_decoration_less(win))
        return;

    bool need_frame = (win->frame_g == NULL);
    bool winr_fixed = false;

    if(check_xwm(x)) {
        /*mirrors what xwm's getWinSpace adds around the workspace*/
        bool edge = win->xinfo->state == XWIN_STATE_MAX;
        bool deco = ((win->xinfo->style & XWIN_STYLE_NO_TITLE) == 0 &&
                x->config.xwm_theme.titleH > 0) ||
                (!edge && (win->xinfo->style & XWIN_STYLE_NO_FRAME) == 0 &&
                (x->config.xwm_theme.frameW > 0 ||
                x->config.xwm_theme.shadow > 0));

        if(deco &&
                memcmp(&win->xinfo->winr, &win->xinfo->wsr, sizeof(grect_t)) == 0) {
            grect_t winr;
            get_xwm_win_space(x, (int)win->xinfo->style, (int)win->xinfo->state,
                    &win->xinfo->wsr, &winr);
            if(memcmp(&winr, &win->xinfo->winr, sizeof(grect_t)) != 0) {
                memcpy(&win->xinfo->winr, &winr, sizeof(grect_t));
                /*frame_g is sized from winr and the hit-test areas are derived
                  from it, so the corrected rect invalidates both*/
                need_frame = true;
                winr_fixed = true;
            }
        }

        /*the close/min/max/resize rects are absolute screen coords computed
          from winr: refetch them whenever they are missing, were refused, or
          the rect they describe just changed. Runs after the repair above so
          they are never fetched for a winr that is about to be replaced.*/
        if(winr_fixed || !win->frame_areas_valid)
            x_update_frame_areas(x, win);
    }

    if(!need_frame)
        return;

    /*draw_win and prepare_win_content both bail out on a NULL frame_g, so a
      window without one is never composited at all. shm can run out in the
      middle of a resize burst: retry here every step instead of leaving the
      window blank for good, which is what the old early return did.*/
    if(win->frame_g != NULL) {
        x_free_canvas(x, win->frame_g);
        win->frame_g = NULL;
    }
    /*publishes -1 right away: an id pointing at freed memory is worse than
      no id*/
    win->xinfo->frame_g_shm_id = -1;

    /*graph_new_shm allocates its own keyed shm canvas: the buffer and the
      shm id both travel inside frame_g, no window-level mirrors*/
    win->frame_g = graph_new_shm(win->xinfo->winr.w, win->xinfo->winr.h);
    if(win->frame_g == NULL)
        return; //retried on the next step
    win->xinfo->frame_g_shm_id = win->frame_g->shm_id;
    /*xwm reads this off the published id to decide whether it may drive g2d
      on the frame canvas. Leaving a freed buffer's id behind would point
      g2d at memory that no longer backs the frame - garbled decorations
      over a correct frame.*/
    win->frame_dirty = true;
    win->frame_full = true; //fresh frame_g canvas: the whole ring must be drawn
    win->shadow_valid = false;
    /*the outer rect moved: whatever the scan-out holds there (workspace
      pixels drawn at the undecorated offset) has to be repainted over*/
    x_dirty(x, win->xinfo->display_index);
}

int do_xwin_top(int fd, int from_pid, x_t* x) {
    if(fd < 0)
        return -1;
    
    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL || win->xinfo == NULL)
        return -1;
    if(win->off_space || !win->xinfo->visible)
        return 0;
    xwin_top(x, win);
    return 0;
}

int do_xwin_try_focus(int fd, int from_pid, x_t* x) {
    if(fd < 0)
        return -1;
    
    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL || win->xinfo == NULL)
        return -1;
    if(win->off_space || !win->xinfo->visible)
        return 0;

    xwin_top(x, win);
    try_focus(x, win);
    return 0;
}

int do_xwin_set_busy(int fd, int from_pid, proto_t* in, x_t* x) {
    if(fd < 0)
        return -1;

    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL)
        return -1;

    win->busy = (bool)proto_read_int(in);

    if(get_mouse_owner(x, NULL) == win)
        x_cursor_set_busy(x, win->busy);
    return 0;
}

/*Arm or release the persistent popup pointer grab (see x_current_t.popup_grab
  and mouse_handle). Qt calls this through QPlatformWindow::setMouseGrabEnabled
  on the top-level popup when a menu cascade opens, and on the same window when
  the last popup closes; while it is held every mouse event routes to that
  window raw so Qt can drive the whole cascade off one global-coordinate stream.*/
int do_xwin_grab_mouse(int fd, int from_pid, proto_t* in, x_t* x) {
    if(fd < 0)
        return -1;

    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL || win->xinfo == NULL)
        return -1;

    bool grab = (bool)proto_read_int(in);
    if(grab) {
        /*an invisible window cannot own the grab: Qt makes the popup visible
          (show_sys) before it grabs (openPopup), so a refused grab here means
          the window really is not up and the caller should know*/
        if(win->off_space || !win->xinfo->visible)
            return -1;
        /*the owner takes over mouse routing entirely from here. Drop any
          transient drag/press grab the click that opened the popup armed on
          its own window: that click's release now goes to the popup raw and
          never reaches mouse_xwin_handle's UP branch, so leaving win_drag or
          mouse_grab latched would hijack routing once the popup closes.*/
        x->current.win_drag = NULL;
        x->current.drag_state = 0;
        x->current.mouse_grab = NULL;
        x->current.popup_grab = win;
    }
    else {
        /*only the owner releases its own grab: a release arriving from another
          window, or a stale one after the owner was replaced, must not drop
          somebody else's*/
        if(x->current.popup_grab == win)
            x->current.popup_grab = NULL;
    }
    return 0;
}

static void mark_all_frame_dirty(x_t* x, int32_t disp_index) {
    xwin_t* w = x->win_tail; 
    while(w != NULL) {
        xwin_t* p = w->prev;
        if(w->xinfo != NULL &&
                (w->xinfo->display_index == (uint32_t)disp_index || disp_index < 0)) {
            w->frame_dirty = true; //mark dirty temporary
            w->frame_full = true;  //whole-display rebuild: every ring from scratch
        }
        w = p;
    }
    x_dirty(x, disp_index);
}

static graph_t* x_window_canvas(x_t* x, int w, int h) {
    graph_t* g=graph_new_shm(w,h);
    if(!g) {
        x_motion_trim();
        g=graph_new_shm(w,h);
    }
    /* A live transition can still pin two large canvases. Give the
       workspace priority, including the old frame retained for zoom. */
    if(!g && x_transition_active()) {
        x_motion_cancel(x);
        x_slide_cancel(x);
        x_motion_trim();
        g=graph_new_shm(w,h);
    }
    return g;
}

int xwin_update_info(int fd, int from_pid, proto_t* in, proto_t* out, x_t* x) {
    if(fd < 0)
        return -1;

    int32_t xinfo_shm_id = proto_read_int(in);
    if(xinfo_shm_id == -1)
        return -1;
    uint8_t type = proto_read_int(in);
    
    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL)
        return -1;

    if(win->xinfo == NULL)
        win->xinfo = shmat(xinfo_shm_id, 0, 0);
    if(win->xinfo == (void*)-1) {
        win->xinfo = NULL;
        return -1;
    }
    /* A reusable transient owned by the menu bar should open on whichever
       desktop requested it, rather than stay bound to its first desktop. */
    if(win->xinfo->style & XWIN_STYLE_SPACE_POPUP) {
        win->space = x->active_space;
        win->off_space = false;
    }
    const uint32_t display = win->xinfo->display_index;
    graph_t* screen = x_display_graph(x, display);
    if(!screen)
        return -1;
    if(win->xinfo->ws_g_shm_id == 0 && win->ws_g == NULL)
        win->xinfo->ws_g_shm_id = -1;
    if(win->xinfo->ws_g2_shm_id == 0 && win->ws_g2 == NULL)
        win->xinfo->ws_g2_shm_id = -1;
    if(win->xinfo->ws_g_buffer_shm_id == 0)
        win->xinfo->ws_g_buffer_shm_id = -1;
    if(win->xinfo->frame_g_shm_id == 0 && win->frame_g == NULL)
        win->xinfo->frame_g_shm_id = -1;

    if((win->xinfo->style & XWIN_STYLE_LAUNCHER) != 0)
        x->win_launcher = win;
    if((win->xinfo->style & XWIN_STYLE_XIM) != 0)
        x->im_state.win_xim = win;

    /*Apply the client-staged geometry handoff first, inside x_server_lock and
      before anything below reads wsr/state. The client no longer writes the
      live wsr/state the compositor samples concurrently (that let a frame pair
      a new wsr with a stale winr/buffer: frame drawn at the wrong offset, or an
      under-copied workspace tearing); it stages wsr_pending + state_pending and
      raises geom_pending instead. Consuming them here means live geometry and
      the rebuilt buffers below only ever change together, atomically w.r.t. the
      compositor. geom_pending is read + cleared first, bracketed by barriers, so
      a torn wsr_pending can never be observed. This runs before the wsr_w/winr_w
      snapshot below, which then compares against the freshly applied geometry.*/
    /*Snapshot the geometry before the client's pending handoff so a transient
      xwm refusal during a pure position move can be repaired below without
      losing the frame margin we already had.*/
    grect_t wsr_pre = win->xinfo->wsr;
    uint32_t old_state = win->xinfo->state;
    grect_t winr_pre = win->xinfo->winr;

    bool staged = win->xinfo->geom_pending;
    if(staged) {
        __sync_synchronize();
        win->xinfo->wsr = win->xinfo->wsr_pending;
        win->xinfo->state = win->xinfo->state_pending;
        win->xinfo->geom_pending = 0;
        __sync_synchronize();
    }

    /* Only Misa's normal, decorated windows have translation-invariant
       margins and hit areas. The first move primes the backdrop; later
       moves can be coalesced until the next compositor step. */
    xinfo_t* info=win->xinfo;
    bool move=staged && type==X_UPDATE_REFRESH && info->state==XWIN_STATE_NORMAL &&
        old_state==info->state && info->visible && info->is_main && !info->alpha &&
        win->ready && !win->off_space && win->frame_g && win->frame_areas_valid &&
        !win_decoration_less(win) && !strcmp(x->config.theme.name,"misa") &&
        !x_transition_active() && !overview_active(display) && !x->current.win_drag &&
        !x->current.drag_band_valid && wsr_pre.w==info->wsr.w && wsr_pre.h==info->wsr.h &&
        (wsr_pre.x!=info->wsr.x || wsr_pre.y!=info->wsr.y);
    if(move && win->track_move && win->move_style==info->style &&
            win->backdrop_valid && !x->displays[display].dirty &&
            !x->xwm_changed && check_xwm(x)) {
        int64_t dx=(int64_t)info->wsr.x-wsr_pre.x, dy=(int64_t)info->wsr.y-wsr_pre.y;
        if((int64_t)winr_pre.x+dx>=0 && (int64_t)winr_pre.y+dy>=0 &&
                winr_pre.x+dx+winr_pre.w<=screen->w && winr_pre.y+dy+winr_pre.h<=screen->h &&
                winr_pre.x>=0 && winr_pre.y>=0 &&
                (int64_t)winr_pre.x+winr_pre.w<=screen->w &&
                (int64_t)winr_pre.y+winr_pre.h<=screen->h) {
            grect_t* areas[]={&info->winr,&win->r_title,&win->r_close,&win->r_min,
                    &win->r_max,&win->r_resize,&win->r_resize_left};
            for(unsigned i=0;i<sizeof areas/sizeof areas[0];i++) {
                areas[i]->x+=dx;
                areas[i]->y+=dy;
            }
            win->move_pending=true;
            win->dirty=win->frame_dirty=win->frame_full=true;
            x_repaint_req(x,display);
            return 0;
        }
    }
    win->move_pending=false;
    win->track_move=move;
    win->move_style=info->style;
    if(xwin_apply_geometry(x, win, type, &wsr_pre, &winr_pre, old_state) != 0)
        return -1;

    /*a hidden window's shadow gets painted over by whatever moves in below
      it, so it has to be blended fresh when the window shows again*/
    if(!win->xinfo->visible) {
        win->shadow_valid = false;

        /*hiding is not deleting: an invisible window keeps its list slot, so
          nothing re-homes the server focus the way x_del_win does. A popup that
          hid while it held the focus (Qt hides its menus exactly this way) would
          leave x->win_focus dangling on a window nobody can see, and keyboard
          and IME events would keep routing to it until the next click happened
          to re-focus - the "app went dead after a submenu closed" symptom. Drop
          a grab it still owned and hand focus to the topmost visible focusable
          window: the parent menu while a cascade is still open, the application
          window once the last popup is gone.*/
        if(x->current.popup_grab == win)
            x->current.popup_grab = NULL;
        if(x->current.mt_grab == win)
            x->current.mt_grab = NULL;
        if(x->win_focus == win) {
            xwin_t* nf = get_top_focus_win(x, false);
            if(nf != NULL && nf != win)
                try_focus(x, nf);
            else
                x_unfocus(x);
        }
    }
    return 0;
}

/*Geometry and canvas refresh shared by the client UPDATE_INFO path and the
  server-side xwm theme apply: clamp the workspace, recompute the MAX
  workspace against the current theme, ask xwm for the outer rect and
  rebuild the canvases whenever either size moved. wsr_pre/winr_pre are the
  rects from before the operation so a transient xwm refusal on a pure move
  can be repaired without churning the window into a REBUILD.*/
int xwin_apply_geometry(x_t* x, xwin_t* win, uint8_t type,
        const grect_t* wsr_pre, const grect_t* winr_pre, uint32_t old_state) {
    const uint32_t display = win->xinfo->display_index;
    graph_t* screen = x_display_graph(x, display);
    if(!screen)
        return -1;
    int wsr_w = win->xinfo->wsr.w;
    int wsr_h = win->xinfo->wsr.h;
    int winr_w = win->xinfo->winr.w;
    int winr_h = win->xinfo->winr.h;
    
    if((win->xinfo->style & XWIN_STYLE_NO_TITLE) == 0) {
        int minw = 0, minh = 0;
        x_get_min_size(x, win, &minw, &minh);
        if(win->xinfo->wsr.w < minw)
            win->xinfo->wsr.w = minw;
        if(win->xinfo->wsr.h < minh)
            win->xinfo->wsr.h = minh;

        // Keep newly opened title controls reachable below the menu bar.
        if(!winr_w && !winr_h && win->xinfo->state == XWIN_STATE_NORMAL &&
                !strcmp(x->config.theme.name, "misa")) {
            grect_t area = x_work_area(x, display);
            int title = x->config.xwm_theme.titleH;
            int border = x->config.xwm_theme.frameW;
            int y = area.y + title + border + title/4;
            int max_height = area.y+area.h - y - border - title/4;
            grect_t* ws = &win->xinfo->wsr;
            if(!(win->xinfo->style & XWIN_STYLE_NO_RESIZE) &&
                    max_height >= minh && ws->h > max_height)
                ws->h = max_height;
            int bottom_aligned = area.y + area.h - ws->h - border - title/4;
            if(ws->y > bottom_aligned)
                ws->y = bottom_aligned;
            if(ws->y < y)
                ws->y = y;
        }
        int32_t maxh = screen->h - x->config.xwm_theme.titleH;
        if(win->xinfo->wsr.h > maxh)
            win->xinfo->wsr.h = maxh;
    }

    if(win->xinfo->state == XWIN_STATE_MAX) {
        win->xinfo->wsr.x = 0;
        win->xinfo->wsr.w = screen->w;

        if((win->xinfo->style & XWIN_STYLE_NO_TITLE) == 0) {
            grect_t area = x_work_area(x, display);
            win->xinfo->wsr.y = area.y + x->config.xwm_theme.titleH;
            win->xinfo->wsr.h = area.h - x->config.xwm_theme.titleH;
        }
        else {
            win->xinfo->wsr.y = 0;
            win->xinfo->wsr.h = screen->h;
        }
    }

    if(wsr_w != win->xinfo->wsr.w || wsr_h != win->xinfo->wsr.h) {
        type = type | X_UPDATE_REBUILD | X_UPDATE_REFRESH;
    }

    if(get_xwm_win_space(x, (int)win->xinfo->style, (int)win->xinfo->state,
            &win->xinfo->wsr,
            &win->xinfo->winr) != 0)	
        return -1;

    /*A transient xwm refusal makes get_xwm_win_space fall back to winr == wsr.
      On a pure position move the workspace size is unchanged, so that collapse
      must not churn the window into a REBUILD below: a REBUILD clears ready and
      the compositor then skips the window for ~X_NOT_READY_TIMEOUT_MS until a
      repaint is re-accepted, which is the keyboard vanishing mid-drag. Reapply
      the frame margin we already had to the new workspace rect (position tracks
      the move, size keeps the decoration); the per-step xwin_revalidate_geometry
      re-queries xwm and confirms it on the next cycle.

      Guarded to a valid prior framed winr (winr_pre encloses wsr_pre and is
      non-empty) so the open case (winr still 0x0) keeps the plain wsr fallback
      and never sizes a frame buffer to zero, and a genuine resize is left to the
      wsr-change REBUILD above.*/
    if(wsr_w == win->xinfo->wsr.w && wsr_h == win->xinfo->wsr.h &&
            win->xinfo->winr.w == win->xinfo->wsr.w &&
            win->xinfo->winr.h == win->xinfo->wsr.h &&
            winr_pre->w > 0 && winr_pre->h > 0 &&
            winr_pre->w >= wsr_pre->w && winr_pre->h >= wsr_pre->h) {
        win->xinfo->winr.x = win->xinfo->wsr.x - (wsr_pre->x - winr_pre->x);
        win->xinfo->winr.y = win->xinfo->wsr.y - (wsr_pre->y - winr_pre->y);
        win->xinfo->winr.w = win->xinfo->wsr.w + (winr_pre->w - wsr_pre->w);
        win->xinfo->winr.h = win->xinfo->wsr.h + (winr_pre->h - wsr_pre->h);
    }

    /*Keep the title bar on screen: a client may open its workspace at y=0,
      which puts the decorated outer rect above the screen top and clips the
      title band (the eye then reads an off-center title in what is left).
      Shift the whole window down so the outer rect starts at the screen top,
      like the classic Mac constrains a window to keep its title bar visible.
      Position-only shift: sizes stay, so no rebuild is needed.*/
    if(win->xinfo->winr.y < 0) {
        int dy = -win->xinfo->winr.y;
        win->xinfo->winr.y += dy;
        win->xinfo->wsr.y += dy;
    }

    int32_t prior_frame=win->frame_g ? win->frame_g->shm_id : -1;
    x_motion_update(x, win, *winr_pre, *wsr_pre, old_state);
    /* frame_g is sized from winr, not wsr. Theme/style/title changes can
     * change the outer frame size even when the workspace size stays the
     * same, so force a rebuild whenever winr geometry changes. */
    if(winr_w != win->xinfo->winr.w || winr_h != win->xinfo->winr.h) {
        type = type | X_UPDATE_REBUILD | X_UPDATE_REFRESH;
    }
    
	/*Opaque fullscreen clients have no frame path at all.  Keep frame_g for
	 *translucent decoration-less clients because workspace blur/compositing may
	 * still need it.*/
	bool decoration_less = win_decoration_less(win) && !win->xinfo->alpha;
	if((type & X_UPDATE_REBUILD) != 0 ||
			win->ws_g == NULL ||
			(!decoration_less && win->frame_g == NULL)) {

        /*a painter thread may be parked in proc_block_by(xinfo->win) on the
          old ws_g. Release the handshake before freeing it: clear the flag
          and wake the thread so xwin_repaint returns instead of blocking
          forever, and so it re-fetches the new shm id on its next paint.
          This runs inside the UPDATE_INFO IPC (caller holds x_server_lock);
          the wakeup itself is a plain syscall and needs no extra locking.*/
        uint64_t rebuild_start=x_now_us();
        x_update_release(x, win);
        win->backdrop_valid = false;
        /* Release all WM mappings in one synchronous call, including an
           old frame now owned exclusively by the in-flight animation. */
        int32_t ids[3];
        int count=0;
        if(win->ws_g) ids[count++]=win->ws_g->shm_id;
        if(win->ws_g2) ids[count++]=win->ws_g2->shm_id;
        if(prior_frame>=0) ids[count++]=prior_frame;
        if(count) x_release_canvases(x,0,ids,count);

        if(win->ws_g != NULL) {
            graph_free(win->ws_g);
            win->ws_g = NULL;
        }
        win->xinfo->ws_g_shm_id = -1;

        if(win->ws_g2 != NULL) {
            graph_free(win->ws_g2);
            win->ws_g2 = NULL;
        }
        win->xinfo->ws_g2_shm_id = -1;

        win->xinfo->ws_g_buffer_shm_id = -1;

        if(win->frame_g != NULL) {
            graph_free(win->frame_g);
            win->frame_g = NULL;
        }
        win->xinfo->frame_g_shm_id = -1;

        win->frame_dirty = true;
        win->frame_full = true; //rebuilt canvases: the whole ring must be drawn
        win->ready = false;
        win->not_ready_ms = 0; //restart the stuck-window timeout
        win->repaint_req_ms = 0;
        win->paint_ms = 0;     //the old canvas is gone, so is any claim on it
        win->accept_ms = 0;

        /*graph_new_shm allocates its own keyed shm canvas: the buffer and
          the shm id both travel inside the graph, no window-level mirrors*/
        win->ws_g = x_window_canvas(x,win->xinfo->wsr.w, win->xinfo->wsr.h);
        if(win->ws_g == NULL) {
            /*the scattered shm window is exhausted: on a 4K panel one frame
              canvas is ~31MB, so a full-screen window plus the display's
              scan-out/back buffers can overrun it. Without this log the
              failure only shows up in the client ("xwin open failed") and
              looks like an app that started but has no window.*/
            slog("xserverd: window '%s' workspace shm %dx%d failed: "
                    "shm window exhausted\n", win->xinfo->title,
                    win->xinfo->wsr.w, win->xinfo->wsr.h);
            return -1;
        }
        win->xinfo->ws_g_shm_id = win->ws_g->shm_id;
        /* graph_new_shm uses IPC_EXCL. shm_phys_alloc already zeroed the
           pages while they were cacheable, before mapping them for DMA. */
        win->frost_coverage.valid=false;
        win->frost_mask_valid=false;

        /*fps_async double-buffering: allocate the handoff buffer ws_g2 and
          publish it. The client always renders into ws_g and, at present, copies
          ws_g -> ws_g2 (the "flip") so ws_g2 is a stable frame the server can
          snapshot while the client keeps painting ws_g - no blocking, no tearing.
          When fps_async is off ws_g2 stays NULL and the client uses the blocking
          single-buffer handshake.*/
        win->xinfo->fps_async = x->config.fps_async && !win->xinfo->fps_async_force_sync;
        if(win->xinfo->fps_async) {
            win->ws_g2 = x_window_canvas(x,win->xinfo->wsr.w, win->xinfo->wsr.h);
            if(win->ws_g2 == NULL) {
                /*no shm left for the handoff buffer: fall back to the blocking
                  single-buffer handshake for THIS window instead of destroying
                  it. Tearing it down here freed ws_g too and returned -1, which
                  left the client with ws_g_shm_id == -1 for good - xwin_open
                  does not retry - so the window ran but never drew anything.
                  ws_g stays valid and front_index 0 keeps win_comp_src on it.*/
                slog("xserverd: window '%s' fps_async handoff shm %dx%d "
                        "failed, using single buffer\n", win->xinfo->title,
                        win->xinfo->wsr.w, win->xinfo->wsr.h);
                win->xinfo->fps_async = false;
                win->xinfo->ws_g2_shm_id = -1;
            }
            else {
                win->xinfo->ws_g2_shm_id = win->ws_g2->shm_id;
            }
        }
        /*reset the handshake state on every rebuild: front_index 0 means "no
          flip published yet", so the server will not snapshot until the client's
          first present sets front_index=1 with a fresh ws_g2 copy.*/
        win->xinfo->back_index = 0;
        win->xinfo->front_index = 0;
        win->xinfo->update_requested = 0;

        /*Publish the compositor's source for xwm. There is no private snapshot
          any more - the compositor reads the buffer the client published into,
          so that is what xwm has to blend decorations over, and one full-frame
          copy per window per frame is gone. Until the first present this is
          ws_g in both modes (front_index is 0, so win_comp_src picks ws_g);
          x_accept_update republishes it whenever the source moves. xwm is only
          ever handed it from inside draw_win, which win_src_stable gates on the
          client's painting flag, so it still never samples a half-drawn frame.
          Not allocating the snapshot also frees a whole wsr-sized shm
          segment per window.*/
        win->xinfo->ws_g_buffer_shm_id = win->ws_g->shm_id;

		/*A fullscreen/no-decoration client has no frame ring.  Keeping a
		 *second display-sized canvas here wastes the exact memory needed by
		 *GUI-launched GPU applications and draw_win can composite ws_g directly.*/
		if (decoration_less) {
			win->frame_g = NULL;
			win->xinfo->frame_g_shm_id = -1;
		} else {
		win->frame_g = x_window_canvas(x,win->xinfo->winr.w, win->xinfo->winr.h);
		if(win->frame_g == NULL) {
            slog("xserverd: window '%s' frame shm %dx%d failed: "
                    "shm window exhausted\n", win->xinfo->title,
                    win->xinfo->winr.w, win->xinfo->winr.h);
            x_free_canvas(x, win->ws_g);
            win->ws_g = NULL;
            win->xinfo->ws_g_shm_id = -1;
            if(win->ws_g2 != NULL) {
                x_free_canvas(x, win->ws_g2);
                win->ws_g2 = NULL;
                win->xinfo->ws_g2_shm_id = -1;
            }
            win->xinfo->fps_async = false;
            win->xinfo->ws_g_buffer_shm_id = -1;
			return -1;
        }
        win->xinfo->frame_g_shm_id = win->frame_g->shm_id;
		}
        x_phase(PH_REBUILD,rebuild_start);
    }
    x_update_frame_areas(x, win);
    if((type & X_UPDATE_REFRESH) != 0 || win->xinfo->alpha) {
        mark_all_frame_dirty(x, win->xinfo->display_index);
    }
    return 0;
}

int x_win_space(x_t* x, proto_t* in, proto_t* out) {
    grect_t r;
    int style = proto_read_int(in);
    int state = proto_read_int(in);
    /*a query out of range is treated as a normal window, the same way an
      unknown state would be*/
    if(state < XWIN_STATE_NORMAL || state > XWIN_STATE_MAX)
        state = XWIN_STATE_NORMAL;
    proto_read_to(in, &r, sizeof(grect_t));
    get_xwm_win_space(x, style, state, &r, &r); 
    PF->add(out, &r, sizeof(grect_t));
    return 0;
}

static int x_repaint_all_win(x_t* x) {
    xevent_t ev;
    ev.type = XEVT_WIN;
    ev.value.window.event = XEVT_WIN_REPAINT;

    xwin_t* win = x->win_tail;
    while(win != NULL) {
        if(win->xinfo != NULL) 
            win->xinfo->update_theme = true;
        x_push_event(x, win, &ev);
        win = win->prev;
    }
    return 0;
}

int x_dev_load_theme(x_t* x, proto_t* in, proto_t* out) {
    PF->clear(out);
    const char* name = proto_read_str(in);
    if(name == NULL)
        return -1;
    return x_load_theme(x, name, &x->config.theme);
}

int x_dev_get_theme(x_t* x, proto_t* in, proto_t* out) {
    PF->clear(out);
    PF->add(out, &x->config.theme, sizeof(x_theme_t));
    return 0;
}

int x_dev_set_theme(x_t* x, proto_t* in, proto_t* out) {
    int32_t sz;
    x_theme_t* theme = (x_theme_t*)proto_read(in, &sz);
    if(theme == NULL || sz != sizeof(x_theme_t))
        return -1;
    memcpy(&x->config.theme, theme, sz);
    x_repaint_all_win(x);
    return 0;
}

static int xwm_theme_update(x_t* x) {
    if(!check_xwm(x))
        return 0;

    proto_t in;
    /*only the live xwm struct: the WM keeps its own theme_name (its own
      name) for handler-context file lookups - a GET_THEME callback here
      would deadlock, since this handler goes on to wait for GET_WIN_SPACE*/
    PF->init(&in)->add(&in, &x->config.xwm_theme, sizeof(xwm_theme_t));
    int res = ipc_call(x->xwm_pid, XWM_CNTL_SET_THEME, &in, NULL);
    PF->clear(&in);

    /*the outer size of every window depends on the theme, so all of them
      are checked against it and resized where needed*/
    if(res == 0) {
        xwin_t* win = x->win_head;
        while(win != NULL) {
            xwin_t* next = win->next;
            if(win->xinfo != NULL && !win_decoration_less(win)) {
                grect_t wsr_pre = win->xinfo->wsr;
                grect_t winr_pre = win->xinfo->winr;
                /*the same refresh a client REFRESH update runs: the new
                  titleH/frameW/shadow move the outer rect (and the MAX
                  workspace), so the canvases are rebuilt where sizes moved.
                  Without it the ring keeps its old picture until the next
                  focus change happens to run this path for the window.*/
                if(xwin_apply_geometry(x, win, X_UPDATE_REFRESH,
                            &wsr_pre, &winr_pre, win->xinfo->state) == 0) {
                    /*rebuilt canvases carry new shm ids: tell the client to
                      remap and redraw, exactly like the desktop theme path*/
                    win->xinfo->update_theme = true;
                    xevent_t ev;
                    ev.type = XEVT_WIN;
                    ev.value.window.event = XEVT_WIN_REPAINT;
                    x_push_event(x, win, &ev);
                }
            }
            else {
                xwin_revalidate_geometry(x, win);
            }
            win = next;
        }
    }

    x_dirty(x, -1);
    return res;
}

int x_dev_load_xwm_theme(x_t* x, proto_t* in, proto_t* out) {
    PF->clear(out);
    const char* name = proto_read_str(in);
    if(name == NULL)
        return -1;

    cursor_init(name, &x->cursor);
    if(x_load_xwm_theme(x, name, &x->config.xwm_theme) != 0)
        return -1;
    return xwm_theme_update(x);
}

int x_dev_get_xwm_theme(x_t* x, proto_t* in, proto_t* out) {
    PF->clear(out);
    PF->add(out, &x->config.xwm_theme, sizeof(xwm_theme_t));
    return 0;
}

int x_dev_set_xwm_theme(x_t* x, proto_t* in, proto_t* out) {
    int32_t sz;
    xwm_theme_t* theme = (xwm_theme_t*)proto_read(in, &sz);
    if(theme == NULL || sz != sizeof(xwm_theme_t))
        return -1;
    memcpy(&x->config.xwm_theme, theme, sz);
    return xwm_theme_update(x);
}

int x_dev_get_conf(x_t* x, proto_t* out) {
    x_conf_info_t c;
    memset(&c, 0, sizeof(c));
    strncpy(c.theme, x->config.theme_name, sizeof(c.theme)-1);
    /*report the bare WM name: the pane lists /sbin/x/xwm by basename and
      sends the choice back as a bare name for the same resolution rule*/
    const char* base = strrchr(x->config.xwm_fname, '/');
    strncpy(c.xwm, base != NULL ? base+1 : x->config.xwm_fname, sizeof(c.xwm)-1);
    strncpy(c.logo, x->config.logo_fname, sizeof(c.logo)-1);
    c.hidpi = x->config.hidpi;
    c.hidpi_scale = x->config.hidpi_scale;
    c.fps_async = x->config.fps_async;
    PF->clear(out);
    PF->addi(out, 1); //validity marker, see X_DCNTL_GET_POINTER
    PF->add(out, &c, sizeof(c));
    return 0;
}

/*upsert the pane's keys into /etc/x/x.json, keeping every other key (and
  the "#..." comment keys) intact. Runs as uid sys: the file is staged
  0666 by `make final` precisely so this write works regardless of the
  provisioning uid, while the session user's setup app cannot write it.*/
static bool x_conf_save(const x_conf_info_t* c) {
    json_var_t* conf = json_parse_file("/etc/x/x.json");
    if(conf == NULL)
        conf = json_var_new_obj(NULL, NULL);
    json_var_add(conf, "theme", json_var_new_str(c->theme));
    json_var_add(conf, "xwm", json_var_new_str(c->xwm));
    json_var_add(conf, "logo", json_var_new_str(c->logo));
    json_var_add(conf, "hidpi", json_var_new_int(c->hidpi ? 1 : 0));
    json_var_add(conf, "hidpi_scale", json_var_new_float(c->hidpi_scale));
    json_var_add(conf, "fps_async", json_var_new_int(c->fps_async ? 1 : 0));

    char* s = json_var_to_cstr(conf);
    bool ok = false;
    if(s != NULL) {
        int fd = open("/etc/x/x.json", O_WRONLY|O_CREAT|O_TRUNC, 0644);
        if(fd >= 0) {
            int len = (int)strlen(s);
            ok = write(fd, s, len) == len;
            close(fd);
        }
        free(s);
    }
    json_var_unref(conf);
    return ok;
}

int x_dev_set_conf(x_t* x, proto_t* in, proto_t* out) {
    int32_t sz;
    x_conf_info_t* c = (x_conf_info_t*)proto_read(in, &sz);
    PF->clear(out);
    if(c == NULL || sz != sizeof(x_conf_info_t)) {
        PF->addi(out, -1);
        return -1;
    }

    if(!x_conf_save(c)) {
        PF->addi(out, -1);
        return -1;
    }

    /*theme applies live: only the server's own x pack (fonts/colors). The
      xwm theme is keyed by the WM's own name and must not follow the x
      theme selection - frame metrics, wallpaper and cursors stay put.*/
    if(c->theme[0] != 0 && strcmp(c->theme, x->config.theme_name) != 0) {
        strncpy(x->config.theme_name, c->theme, THEME_NAME_MAX-1);
        x_load_theme(x, c->theme, &x->config.theme);
        x_repaint_all_win(x);
    }

    /*xwm switch: resolve like read_config, then defer the kill/spawn to
      xserver_step - never fork inside a (possibly hijacked) IPC handler*/
    char fname[FS_FULL_NAME_MAX];
    memset(fname, 0, sizeof(fname));
    if(c->xwm[0] != 0) {
        if(strchr(c->xwm, '/') != NULL)
            strncpy(fname, c->xwm, FS_FULL_NAME_MAX-1);
        else
            snprintf(fname, FS_FULL_NAME_MAX-1, "/sbin/x/xwm/%s", c->xwm);
    }
    if(strcmp(fname, x->config.xwm_fname) != 0) {
        strncpy(x->config.xwm_fname, fname, FS_FULL_NAME_MAX-1);
        /*a different WM brings its own theme pack (by its name): load it
          before the spawn so the new process adopts it; live tweaks of the
          old WM do not carry across WMs*/
        const char* base = strrchr(fname, '/');
        xserver_load_xwm_theme(x, base != NULL ? base+1 : fname);
        x->xwm_spawn_pending = true;
    }

    /*logo path is kept for the pane and the next restart; the live logo
      graph stays. hidpi / hidpi_scale / fps_async are persist-only: they
      reshape every window buffer and theme metric, so a restart applies
      them cleanly instead of a half-rescaled live desktop.*/
    strncpy(x->config.logo_fname, c->logo, FS_FULL_NAME_MAX-1);

    PF->addi(out, 0);
    return 0;
}

int x_get_desktop_space(x_t* x, proto_t* in, proto_t* out) {
    uint8_t disp_index = proto_read_int(in);

    PF->clear(out);
    if(disp_index >= DISP_MAX) {
        PF->addi(out, -1);
        return -1;
    }

    x_display_t* disp = &x->displays[disp_index];
    PF->addi(out, 0);
    PF->add(out, &disp->desktop_rect, sizeof(grect_t));
    return 0;
}

int x_set_desktop_space(x_t* x, proto_t* in, proto_t* out) {
    uint8_t disp_index = proto_read_int(in);

    PF->clear(out);
    if(disp_index >= DISP_MAX) {
        PF->addi(out, -1);
        return -1;
    }

    x_display_t* disp = &x->displays[disp_index];
    grect_t r;
    proto_read_to(in, &r, sizeof(grect_t));
    PF->addi(out, 0);

    if(r.x == disp->desktop_rect.x &&
            r.y == disp->desktop_rect.y &&
            r.w == disp->desktop_rect.w &&
            r.h == disp->desktop_rect.h)
        return 0;
    memcpy(&disp->desktop_rect, &r, sizeof(grect_t));

    xevent_t ev;
    ev.type = XEVT_WIN;
    ev.value.window.event = XEVT_WIN_REORG;

    xwin_t* win = x->win_head;
    while(win != NULL) {
        if(win->xinfo != NULL && win->xinfo->display_index == disp_index) {
            x_push_event(x, win, &ev);
        }
        win = win->next;
    }
    return 0;
}

int xwin_call_xim(x_t* x, proto_t* in, proto_t* out) {
    if(x->im_state.win_xim == NULL) {
        PF->clear(out)->addi(out, -1);
        return -1;
    }

    if(proto_read_int(in) == 0) {
        /*the input session is over: the unplug edge must not revive the XIM*/
        x->im_state.xim_wanted = false;
        hide_win(x, x->im_state.win_xim);
    }
    else {
        /*remember the open input session even when a physical keyboard
          forces the XIM down: the unplug edge restores it only while wanted*/
        x->im_state.xim_wanted = true;
        if(x->im_state.phys_kbd_connected)
            /*a physical keyboard (USB/BT) is attached: refuse to pop the
              on-screen XIM and make sure it is down. phys_kbd_connected is a
              cached flag refreshed by the paced probe in xserver_step, so this
              runs without any IPC under the server lock.*/
            hide_win(x, x->im_state.win_xim);
        else
            show_win(x, x->im_state.win_xim);
    }
    PF->clear(out)->addi(out, 0);
    return 0;
}

/*
 * Enumerate every keyboard node under /dev (keyb0, keyb1, ...) and ask each
 * hid_keybd daemon whether a physical keyboard is attached upstream. The
 * daemon answers its "state" dev_cmd with "connected=1" while a real USB or
 * BT keyboard is present.
 *
 * Tri-state return so a failed query can never masquerade as an unplug:
 *   1  a keyboard definitively reports connected;
 *   0  the keyboard daemons were reached and definitively report none (or
 *      there is no keyb node at all);
 *  -1  the query could not be completed (/dev unenumerable, or keyb nodes
 *      exist but every dev_cmd round-trip failed). This means "unknown":
 *      the caller MUST keep its previous state, so a transient IPC failure
 *      under load (e.g. a window opening) cannot fire a spurious detach edge
 *      that pops the on-screen XIM while a keyboard is still attached.
 *
 * Each dev_cmd is a bounded synchronous IPC, but a keyb daemon could still
 * take a moment to answer, so the caller runs this OUTSIDE the server lock
 * (see xserver_step) to keep compositing and input delivery unaffected.
 */
int x_probe_keyboard_connected(void) {
    fsinfo_t dev_info;
    if(vfs_get_by_name("/dev", &dev_info) != 0)
        return -1; /*cannot enumerate /dev: unknown, not "disconnected"*/

    uint32_t num = 0;
    fsinfo_t* kids = vfs_kids(&dev_info, &num);
    if(kids == NULL)
        return -1; /*enumeration failed: unknown*/

    bool saw_keyb = false;   /*at least one keyb* node exists*/
    bool answered = false;   /*at least one keyb daemon gave an authoritative reply*/
    bool connected = false;  /*some daemon reported connected=1*/
    for(uint32_t i = 0; i < num; i++) {
        if(strncmp(kids[i].name, "keyb", 4) != 0)
            continue;
        if(kids[i].mount_pid <= 0)
            continue;
        saw_keyb = true;
        char* st = dev_cmd_by_pid(kids[i].mount_pid, "state");
        if(st == NULL)
            continue; /*no reply from this daemon: inconclusive, try the rest*/
        answered = true;
        if(strstr(st, "connected=1") != NULL)
            connected = true;
        free(st);
        if(connected)
            break;
    }
    free(kids);

    if(connected)
        return 1;
    if(!saw_keyb)
        return 0;  /*no keyboard node at all: definitively none*/
    if(!answered)
        return -1; /*keyb nodes exist but none replied: unknown, keep previous*/
    return 0;      /*reached the daemons, none report a keyboard*/
}
