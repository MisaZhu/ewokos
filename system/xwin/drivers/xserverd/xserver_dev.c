/*the vdevice interface of the x server: fcntl/open/close/dev_cntl
  callbacks dispatching into the modules, and the main loop step*/
#include "xoverview.h"
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/ipc.h>
#include <ewoksys/proc.h>
#include <ewoksys/klog.h>
#include "xserver.h"
#include "xwin.h"
#include "xmotion.h"
#include "xrepaint.h"
#include "xinput.h"
#include "xpace.h"
#include "xwin_cmd.h"
#include "xtheme.h"

/*serializes every access to the server state (x_t, window list, event
  pools, cursor): IPC_MULTI_TASK serves the requests on concurrent kernel
  worker threads inside this proc, and the main thread's loop_step shares
  the very same state. The lock is held across the handlers' outbound IPC
  to xwm/vfsd too - those servers answer without needing this lock, so no
  cycle can form - but released before the blocking fb flush and the step
  pacing sleep, which must not stall input delivery.*/
pthread_mutex_t x_server_lock;

/* A discrete input can arrive anywhere in the idle part of a display
 * period. Wake the compositor on its own token, then look only for a
 * published handoff. No wakeup per repaint or pointer motion. */
/* A cold client can miss more than one poll. Keep a bounded hint
 * across idle slots, consumed on the first focused publish. The X lock
 * serializes the deadline and all writers; readers may skip the lock
 * entirely while the atomic hint is clear. */
#define X_INPUT_PROBE_US 50000u
static uint32_t input_pending;
static uint64_t input_deadline;
static int32_t pace_tid = -1;

static void input_published(void) {
    input_deadline=x_now_us()+X_INPUT_PROBE_US;
    __atomic_store_n(&input_pending, 1, __ATOMIC_RELEASE);
    int32_t tid = __atomic_load_n(&pace_tid, __ATOMIC_ACQUIRE);
    if(tid >= 0)
        proc_wakeup_by(tid, (ewokos_addr_t)&input_pending);
}

static bool wait_for_present(uint64_t target, x_t* x) {
    for(;;) {
        uint64_t now=x_now_us();
        if(now >= target) return false;
        bool probing=__atomic_load_n(&input_pending, __ATOMIC_ACQUIRE);
        if(probing) {
            x_server_lock_enter();
            now=x_now_us();
            xwin_t* w=x->win_focus;
            probing=now<input_deadline && !x->sleeping && w && w->xinfo &&
                w->ready && !w->off_space && w->xinfo->visible && w->xinfo->fps_async;
            bool ready=probing && !w->accept_ms &&
                __atomic_load_n(&w->xinfo->update_requested, __ATOMIC_ACQUIRE);
            if(!probing || ready)
                __atomic_store_n(&input_pending, 0, __ATOMIC_RELEASE);
            x_server_lock_leave();
            now=x_now_us();
            if(now >= target) return false;
            if(ready) return true;
        }
        /* Wakeups can race this block. Even a lost hint can only delay
         * the next poll to the regular slot. Never keep a window pointer
         * or the X lock across the wait. */
        uint32_t delay=xpace_wait(target-now, probing);
        proc_block_timeout((ewokos_addr_t)&input_pending, delay);
    }
}

void x_server_lock_enter(void) {
    pthread_mutex_lock(&x_server_lock);
}

void x_server_lock_leave(void) {
    pthread_mutex_unlock(&x_server_lock);
}

int xserver_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev;
    (void)info;
    x_t* x = (x_t*)p;

    int res = -1;
    x_server_lock_enter();
    if(cmd == XWIN_CNTL_UPDATE_INFO) {
        uint64_t info_start=x_now_us();
        res = xwin_update_info(fd, from_pid, in, out, x);
        x_phase(PH_INFO,info_start);
    }
    else if(cmd == XWIN_CNTL_WORK_SPACE) {
        res = x_win_space(x, in, out);
    }
    else if(cmd == XWIN_CNTL_CALL_XIM) {
        res = xwin_call_xim(x, in, out);
    }
    else if(cmd == XWIN_CNTL_TRY_FOCUS) {
        res = do_xwin_try_focus(fd, from_pid, x);
    }
    else if(cmd == XWIN_CNTL_TOP) {
        res = do_xwin_top(fd, from_pid, x);
    }
    else if(cmd == XWIN_CNTL_SET_BUSY) {
        res = do_xwin_set_busy(fd, from_pid, in, x);
    }
    else if(cmd == XWIN_CNTL_SHORTCUT) {
        xwin_t *owner = x_get_win(x, fd, from_pid);
        int key = in ? proto_read_int(in) : 0;
        res = -1;
        if(owner && owner->xinfo && key >= -'z' && key <= -'a') {
            owner->shortcuts &= ~(1u << (-key - 'a'));
            res = 0;
        } else if(owner && owner->xinfo && key >= 'a' && key <= 'z') {
            uint32_t bit = 1u << (key - 'a');
            xwin_t *w = x->win_head;
            for(; w; w = w->next)
                if(w != owner && (w->shortcuts & bit)) break;
            if(!w) {
                owner->shortcuts |= bit;
                res = 0;
            }
        }
    }
    else if(cmd == XWIN_CNTL_GRAB_MOUSE) {
        res = do_xwin_grab_mouse(fd, from_pid, in, x);
    }
    x_server_lock_leave();
    return res;
}

int xserver_win_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p) {
    (void)dev;
    (void)oflag;
    (void)info;
    if(fd < 0)
        return -1;

    x_t* x = (x_t*)p;
    xwin_t* win = (xwin_t*)malloc(sizeof(xwin_t));
    if(win == NULL)
        return -1;

    memset(win, 0, sizeof(xwin_t));
    win->fd = fd;
    win->from_pid = from_pid;
    win->from_main_pid = proc_getpid(from_pid);
    win->from_main_pid_uuid = proc_get_uuid(win->from_main_pid);
    x_server_lock_enter();
    win->space = x->active_space;
    /* Dialogs and menus follow their owner even if created in background. */
    for(xwin_t* owner=x->win_tail; owner; owner=owner->prev) {
        if(owner->from_main_pid == win->from_main_pid) {
            win->space = owner->space;
            win->off_space = owner->off_space;
            break;
        }
    }
    push_win(x, win);
    x_server_lock_leave();
    return 0;
}

static void xwin_close(x_t* x, xwin_t* win) {
    if(win == NULL || win == x->win_launcher)
        return;

    /* Launcher-style windows (the app drawer) must survive the global
       close-focus chord (Ctrl+E / HOME / END). Guard on the style itself
       rather than only the registered x->win_launcher pointer, which tracks
       just the single last-created launcher and can lag behind. */
    if(win->xinfo != NULL && (win->xinfo->style & XWIN_STYLE_LAUNCHER) != 0)
        return;

    xevent_t ev;
    ev.type = XEVT_WIN;
    ev.value.window.event = XEVT_WIN_CLOSE;
    x_push_event(x, win, &ev);
}
 
static void xwin_launcher(x_t* x, xwin_t* win) {
    if(win == NULL)
        return;

    if(x->win_focus != x->win_launcher) {
        x->win_last = x->win_focus;
        xwin_top(x, x->win_launcher);
    }
}

static int x_set_top(x_t* x, const char* name, proto_t* out, int caller) {
    xwin_t* win = x_get_win_by_name(x, name, caller);
    PF->clear(out)->addi(out, -1);
    if(win != NULL) {
        // Dock activation restores a hidden main window via the same
        // visibility event used for minimize. The client then takes focus.
        if(!win->xinfo->visible) {
            xevent_t e = {0};
            e.type = XEVT_WIN;
            e.value.window.event = XEVT_WIN_VISIBLE;
            e.value.window.v0 = 1;
            x_push_event(x, win, &e);
        }
        else xwin_top(x, win);
        PF->clear(out)->addi(out, 0);
    }
    return 0;
}

int xserver_dev_cntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p) {
    (void)dev;
    x_t* x = (x_t*)p;

    /* Client event polling is on every animated frame; the event pools have
       their own lock, so answer it without waiting for compositing to drop
       x_server_lock. */
    if(cmd == X_DCNTL_GET_EVT) {
        x_get_event(from_pid, ret);
        return 0;
    }
    if(cmd == X_DCNTL_GET_EVT_NODE) {
        x_get_event_node(from_pid, ret);
        return 0;
    }
    x_server_lock_enter();
    if(cmd == DEV_CNTL_REFRESH) {
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_GET_INFO) {
        uint32_t i = 0;
        if(in != NULL)
            i = proto_read_int(in);

        x_display_t* display = &x->displays[i]; //TODO
        xscreen_info_t scr;	
        scr.id = 0;
        scr.fps = x->config.fps;
        scr.size.w = display->g->w;
        scr.size.h = display->g->h;
        scr.g_shm_id = display->g_shm_id;
        PF->add(ret, &scr, sizeof(xscreen_info_t));
    }
    else if(cmd == X_DCNTL_GET_DISP_NUM) {
        PF->addi(ret, x->display_num);
    }
    else if(cmd == X_DCNTL_SET_XWM) {
        x_release_canvases(x, 0, NULL, -1);
        x->xwm_retained_decorations = proto_read_int(in) != 0;
        /*the WM registers with its own name: its theme pack is keyed by that
          name, not the x "theme". Same name (respawn) keeps the live state;
          a different name loads that WM's pack. NULL from an old peer keeps
          whatever boot/SET_CONF loaded.*/
        const char* name = proto_read_str(in);
        if(name != NULL && name[0] != 0 &&
                strcmp(name, x->config.xwm_theme_name) != 0)
            xserver_load_xwm_theme(x, name);
        x->xwm_pid = from_pid;
        x->xwm_uuid = proc_get_uuid(from_pid);
        x->xwm_changed = true;
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_UNSET_XWM) {
        x_release_canvases(x, 0, NULL, -1);
        x->xwm_retained_decorations = false;
        x->xwm_pid = -1;
        x->xwm_changed = false;
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_INPUT) {
        xevent_t ev;
        proto_read_to(in, &ev, sizeof(xevent_t));
        bool discrete=ev.type==XEVT_IM || ev.type==XEVT_IM_VKEYB ||
            ((ev.type==XEVT_MOUSE || ev.type==XEVT_MOUSE_TPAD || ev.type==XEVT_TOUCH) &&
             (ev.state==MOUSE_STATE_UP || ev.state==MOUSE_STATE_DOWN));
        handle_input(x, from_pid, &ev);
        if(discrete && x->config.multi_task && x->config.fps_async)
            input_published();
    }
    else if(cmd == X_DCNTL_DOCK_TILES) {
        x_motion_tiles(x, from_pid, in);
    }
    else if(cmd == X_DCNTL_SPACE) {
        int space = proto_read_int(in);
        if(space == -2) overview_toggle(x);
        else x_switch_space(x, space, false);
        PF->clear(ret)->addi(ret, x->active_space);
    }
    else if(cmd == X_DCNTL_GET_POINTER) {
        /*global pointer position, independent of event routing: a client
          only receives mouse events while the pointer is over one of its
          windows (or it holds a grab), but a pointer query must answer
          with the true desktop position wherever the pointer is. The
          leading 1 marks the reply valid: an old server that does not
          know this cmd returns an empty proto, which the client reads as
          0 and falls back to its event-tracked position instead of (0,0)*/
        PF->addi(ret, 1);
        PF->addi(ret, x->cursor.cpos.x);
        PF->addi(ret, x->cursor.cpos.y);
    }
    else if(cmd == X_DCNTL_GET_DESKTOP_SPACE) {
        x_get_desktop_space(x, in, ret);
    }
    else if(cmd == X_DCNTL_SET_DESKTOP_SPACE) {
        x_set_desktop_space(x, in, ret);
    }
    else if(cmd == X_DCNTL_GET_THEME) {
        x_dev_get_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_SET_THEME) {
        x_dev_set_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_LOAD_THEME) {
        x_dev_load_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_GET_XWM_THEME) {
        x_dev_get_xwm_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_SET_XWM_THEME) {
        x_dev_set_xwm_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_LOAD_XWM_THEME) {
        x_dev_load_xwm_theme(x, in, ret);
    }
    else if(cmd == X_DCNTL_GET_CONF) {
        x_dev_get_conf(x, ret);
    }
    else if(cmd == X_DCNTL_SET_CONF) {
        x_dev_set_conf(x, in, ret);
    }
    else if(cmd == X_DCNTL_SET_TOP) {
        const char* name = proto_read_str(in);
        x_set_top(x, name, ret, from_pid);
    }
    else if(cmd == X_DCNTL_SHOW_CURSOR) {
        x->show_cursor = (bool)proto_read_int(in);
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_NEXT_FOCUS) {
        xwin_t* win = get_next_focus_win(x, true);
        if(win != NULL)
            xwin_top(x, win);
    }
    else if(cmd == X_DCNTL_CLOSE_FOCUS) {
        xwin_close(x, x->win_focus);
    }
    else if(cmd == X_DCNTL_LAUNCHER) {
        xwin_launcher(x, x->win_focus);
    }
    else if(cmd == X_DCNTL_QUIT) {
        x_quit(from_pid);
    }
    x_server_lock_leave();
    return 0;
}

int xserver_win_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node, fsinfo_t* fsinfo, void* p) {
    (void)dev;
    (void)fsinfo;
    x_t* x = (x_t*)p;

    x_server_lock_enter();
    xwin_t* win = x_get_win(x, fd, from_pid);
    if(win == NULL) {
        x_server_lock_leave();
        return -1;
    }

    if(win->busy && get_mouse_owner(x, NULL) == win)
        x_cursor_set_busy(x, false);

    int disp_index = win->xinfo != NULL ? win->xinfo->display_index : -1;
    int main_pid = win->from_main_pid;
    x_del_win(x, win);	
    if(!has_win_by_main_pid(x, main_pid))
        x_quit(main_pid);

    x_dirty(x, disp_index);
    x_server_lock_leave();
    return 0;
}

/*pacing quantum while a window drag is active: drag feedback tracks the
  pointer at ~125Hz instead of the configured frame fps*/
#define X_DRAG_STEP_MS 8

int xserver_step(vdevice_t* dev, void* p) {
    (void)dev;
    x_t* x = (x_t*)p;

    static xpace_t pace;
    static bool retry_flush[DISP_MAX];
    if(x->config.multi_task && x->config.fps_async &&
            __atomic_load_n(&pace_tid, __ATOMIC_RELAXED)<0)
        __atomic_store_n(&pace_tid, gettid(), __ATOMIC_RELEASE);
    static bool follow_async;
    bool collision=false, submitted=false;
    unsigned fps=x->config.fps ? x->config.fps : 60;
    unsigned period=(1000000u+fps/2)/fps;
    static unsigned step;
    uint64_t start=x_now_us();
    if(!pace.retries) step++;

    /*pending xwm switch staged by X_DCNTL_SET_CONF (setup X pane): kill the
      old WM and spawn the new one here in the clean main context, the same
      rule as the mounted hook - never fork inside a hijacked IPC handler.
      Snapshot under the lock, then kill/fork outside it so the syscalls
      never stall input delivery. The new WM registers via X_DCNTL_SET_XWM,
      which revalidates every window's geometry on its own.*/
    if(x->xwm_spawn_pending) {
        char fname[FS_FULL_NAME_MAX];
        int old_pid = -1;
        x_server_lock_enter();
        x->xwm_spawn_pending = false;
        memset(fname, 0, sizeof(fname));
        strncpy(fname, x->config.xwm_fname, FS_FULL_NAME_MAX-1);
        if(check_xwm(x))
            old_pid = x->xwm_pid;
        x->xwm_pid = -1;
        x->xwm_uuid = 0;
        x->xwm_changed = false;
        x_dirty(x, -1);
        x_server_lock_leave();

        if(old_pid > 0)
            kill(old_pid, SIGKILL);
        if(fname[0] != 0) {
            int pid = fork();
            if(pid < 0) {
                slog("xserverd: cannot fork xwm %s\n", fname);
            }
            else if(pid == 0) {
                proc_detach();
                if(proc_exec(fname) != 0)
                    slog("xserverd: exec %s failed\n", fname);
                exit(-1);
            }
        }
    }

    /*physical-keyboard probe: while a real USB/BT keyboard is attached the
      on-screen XIM must not be shown, and when it goes away the XIM comes
      back so touch input is available again. Edge-triggered on the
      connection transition (not level) so an unrelated x_unfocus hide is
      not undone on every pass. Paced to XIM_KBD_POLL_MS and only once an
      XIM window registered. The dev_cmd round-trips run OUTSIDE the server
      lock so a slow keyb daemon can never stall compositing or input; the
      lock is taken only to publish the cached flag and apply the change.*/
    if(!x->sleeping && x->im_state.win_xim != NULL) {
        uint64_t now_kbd = kernel_tic_ms(0);
        if(now_kbd - x->im_state.last_kbd_probe_ms >= XIM_KBD_POLL_MS) {
            x->im_state.last_kbd_probe_ms = now_kbd;
            /*tri-state: 1 attached, 0 definitively none, -1 query failed.
              A -1 (e.g. a dev_cmd round-trip dropped under window-open IPC
              load) MUST NOT be read as an unplug: skip it and keep the
              cached flag, so it can never fire a spurious detach edge that
              pops the XIM while a keyboard is still attached. Only a
              definitive answer updates state and drives the edge.*/
            int conn = x_probe_keyboard_connected();
            if(conn >= 0) {
                bool now = (conn == 1);
                x_server_lock_enter();
                bool prev = x->im_state.phys_kbd_connected;
                x->im_state.phys_kbd_connected = now;
                if(x->im_state.win_xim != NULL && now != prev) {
                    if(now) {
                        /*a physical keyboard just attached: put the XIM down*/
                        hide_win(x, x->im_state.win_xim);
                    }
                    else if(x->win_focus != NULL && x->im_state.xim_wanted) {
                        /*the physical keyboard just went away: bring the XIM
                          back only if a focused window still holds an open
                          input session (asked for the XIM, never revoked it).
                          With no input focus the keyboard stays down instead
                          of popping over the desktop.*/
                        show_win(x, x->im_state.win_xim);
                    }
                }
                x_server_lock_leave();
            }
        }
    }

    /*a new xwm took over: windows sized while the previous one was down
      hold a winr equal to their wsr (the fallback of get_xwm_win_space),
      which no decorated window can have. Re-fetch their geometry before
      anything gets drawn with it*/
    if(x->config.multi_task)
        x_server_lock_enter();
    else
        ipc_disable();

    x_phase(PH_ACQUIRE,start);
    if(x->current.win_drag && x->current.drag_state) period=X_DRAG_STEP_MS*1000;
    if(x->sleeping) {
        /*sleep entry: blank the scan-out once. The flush itself runs
          below with the lock released, like every normal frame flush;
          afterwards the panel stays black until wake.*/
        if(x->sleep_blank) {
            x->sleep_blank = false;
            for(uint32_t i=0; i<DISP_MAX; i++) {
                x_display_t* display = &x->displays[i];
                if(!display->active || display->g == NULL)
                    continue;
                graph_clear(display->g, 0x0);
                display->pending_flush = true;
            }
        }
    }
    else {
        if(x->xwm_changed) {
            if(check_xwm(x)) {
                x->xwm_changed = false;
                /*a different WM brings different titleH/frameW/shadow: run
                  the same REFRESH the theme-apply path runs, so every outer
                  rect and canvas matches the new WM's metrics instead of
                  keeping the old WM's layout (ring drawn at stale rects).*/
                xwin_t* w = x->win_head;
                while(w != NULL) {
                    xwin_t* next = w->next;
                    if(w->xinfo != NULL && !win_decoration_less(w)) {
                        grect_t wsr_pre = w->xinfo->wsr;
                        grect_t winr_pre = w->xinfo->winr;
                        if(xwin_apply_geometry(x, w, X_UPDATE_REFRESH,
                                    &wsr_pre, &winr_pre, w->xinfo->state) == 0) {
                            w->xinfo->update_theme = true;
                            xevent_t ev;
                            ev.type = XEVT_WIN;
                            ev.value.window.event = XEVT_WIN_REPAINT;
                            x_push_event(x, w, &ev);
                        }
                    }
                    w = next;
                }
                /*a replaced WM must redraw every decoration ring. An opaque
                  frame (need_repaint_frame false) is never re-marked dirty by
                  the desktop repaint below, so without this the ring keeps
                  whatever the old WM left - including the zeroed ring from a
                  DRAW_FRAME skipped while the old WM was down, which the
                  opaque blit_win_part composites as a solid black border.
                  Force a full ring redraw per decorated window; the new WM is
                  live here in the step context, so DRAW_FRAME answers.*/
                w = x->win_head;
                while(w != NULL) {
                    if(w->xinfo != NULL && !win_decoration_less(w)) {
                        w->frame_dirty = true;
                        w->frame_full = true;
                    }
                    w = w->next;
                }
                x_dirty(x, -1);
            }
        }

        /*revalidate every window's outer geometry and frame hit-test areas. A new
          xwm leaves windows sized while the previous one was down holding a winr
          equal to their wsr (the get_xwm_win_space fallback), which no decorated
          window can have - but so does a single refused ipc_call during a resize
          drag, and a refused GET_FRAME_AREAS leaves the cached rects describing
          the pre-resize frame. Running this every step heals both on the next
          frame; healthy windows bail out on the winr == wsr tell after a few
          compares, so the scan costs nothing.*/
        if(check_xwm(x)) {
            xwin_t* win = x->win_head;
            while(win != NULL) {
                xwin_revalidate_geometry(x, win);
                win = win->next;
            }
        }

        uint64_t poll_start=x_now_us();
        check_wins(x);
        /*poll the shm UPDATE handshake flags: clients that painted since the
          last step are parked in proc_block_by(xinfo->win), so their ws_g is
          stable while we snapshot it. This replaces the old per-UPDATE IPC
          entirely - the server now runs strictly at its own fps regardless
          of how fast clients repaint (see x_poll_updates). While asleep this
          is skipped too, so blocked painters stay parked until wake.*/
        /* When a focused double-buffered client was producing frames and
           we arrive just before its next publish, poll again after yielding
           the lock instead of missing an entire frame. A pending update is
           still accepted only through the ordinary acquire/commit path. */
        xwin_t* focus=x->win_focus;
        if(focus && focus->xinfo && focus->ready && !focus->off_space &&
                focus->xinfo->visible && focus->xinfo->fps_async) {
            bool publishing=focus->xinfo->update_requested!=0;
            if(publishing && !focus->accept_ms)
                __atomic_store_n(&input_pending, 0, __ATOMIC_RELEASE);
            collision=follow_async && !publishing;
            follow_async=publishing || collision;
        } else follow_async=false;
        x_poll_updates(x);
        x_phase(PH_POLL,poll_start);
        for(uint32_t i=0; i<DISP_MAX; i++) {
            x_display_t* display = &x->displays[i];
            if(!display->active)
                continue;
            display->frame_kind = FPS_NONE;
            display->frame_run = 0;
            uint64_t draw_start=x_now_us();
            uint32_t before=display->paint_wait;
            x_repaint(x, i);
            if(display->paint_wait>before) collision=true;
            if(display->pending_flush) submitted=true;
            if(display->pending_flush && display->frame_kind) x_phase(PH_REPAINT,draw_start);
        }
    }

    if(x->config.multi_task)
        x_server_lock_leave();
    else
        ipc_enable();

    /*the flush is a plain outbound IPC to the fb daemon and touches no
      window state, so it runs with the server lock released. It waits for
      the daemon to finish pushing: display_flush syncs the back buffer into
      the fb shm and the daemon reads that shm for the panel, so the sync
      must not race an in-flight push (tearing/flicker, seen on real panels
      like raspix whose framebuffer is scanned out continuously).*/
    for(uint32_t i=0; i<DISP_MAX; i++) {
        x_display_t* display = &x->displays[i];
        if(!display->active)
            continue;
        if(display->pending_flush) {
            /*the lock is released here, so an input handler worker can run
              while this waits on the daemon: flush_inflight keeps the fast
              cursor redraw out of the scan-out buffer and the ctrl dirty
              list for that window*/
            display->flush_inflight = true;
            if(retry_flush[i]) {
                /* A timed-out push still owns the shared framebuffer.
                   Poll without another blocking wait. Once free, include
                   every repaint accumulated in the private canvas. */
                if(display_busy(&display->display)) continue;
                display_set_dirty(&display->display, NULL, 0);
            }
            uint64_t submit=x_now_us();
            int status=display_flush(&display->display, true);
            if(i==0 && display->frame_kind)
                x_fps_commit(display->frame_kind,step,display->frame_run,start,
                        submit,x_now_us(),status);
            display->frame_kind=FPS_NONE;
            retry_flush[i] = status == 1;
            display->flush_inflight = retry_flush[i];
            display->pending_flush = retry_flush[i];
        }
    }

    /*asleep: the black frame (if any) was just flushed above; nothing
      composites or flushes until wake, so idle at a coarse cadence that
      still answers the wake command promptly. The power key is polled by
      powerd independently of this loop, so wake never depends on it.*/
    if(x->sleeping) {
        pace=(xpace_t){0};
        follow_async=false;
        usleep(X_SLEEP_STEP_MS*1000);
        return 0;
    }

    uint32_t delay=xpace_next(&pace,start,x_now_us(),period,collision && !submitted);
    if(collision && !pace.retries) follow_async=false;
    if(delay && !submitted && !pace.retries && x->config.multi_task &&
            x->config.fps_async && period > X_DRAG_STEP_MS*1000) {
        /* Only rephase idle slots. An active animation stays locked to
         * the regular display cadence, even during a stream of clicks. */
        if(wait_for_present(pace.target, x))
            pace=(xpace_t){0};
    } else if(delay) usleep(delay);
    return 0;
}
