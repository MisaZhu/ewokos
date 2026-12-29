/*the vdevice interface of the x server: fcntl/open/close/dev_cntl
  callbacks dispatching into the modules, and the main loop step*/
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
#include "xrepaint.h"
#include "xinput.h"
#include "xwin_cmd.h"
#include "xtheme.h"

/*serializes every access to the server state (x_t, window list, event
  pools, cursor). In IPC_MULTI_TASK the requests are served on concurrent
  kernel worker threads inside this proc and the main thread's loop_step
  shares the very same state, so the mutex is held across the handlers'
  outbound IPC to xwm/vfsd too - those servers answer without needing this
  lock, so no cycle can form - but released before the blocking fb flush and
  the step pacing sleep, which must not stall input delivery.

  In single-task mode the handlers run BORROWED on the main context (the
  kernel hijacks it), so a handler can never preempt another handler (the
  kernel only dispatches a request when it becomes the queue head) and the
  mutex there is just belt-and-braces. The main loop, however, runs with no
  IPC task active and IS hijackable: any loop_step section that holds the
  non-recursive mutex across a hijack point self-deadlocks - the hijacked
  handler blocks on the very lock the suspended main frame holds, and that
  frame can never resume to release it. Such sections must bar the hijack
  with ipc_disable() instead (outbound IPC still completes under it); see
  x_step_lock/x_step_unlock below, used by every loop_step critical section.*/
pthread_mutex_t x_server_lock;

void x_server_lock_enter(void) {
    pthread_mutex_lock(&x_server_lock);
}

void x_server_lock_leave(void) {
    pthread_mutex_unlock(&x_server_lock);
}

/*guard for a loop_step (main context) critical section. multi_task: the
  mutex serializes against the concurrent handler workers. single-task:
  ipc_disable bars the kernel from hijacking this context into a handler
  that would block on the same state - a plain mutex here would self-deadlock
  (see the file head). Never use this inside an IPC handler: ipc_disable is
  refused while a task is being served and would spin forever.*/
static void x_step_lock(x_t* x) {
    if(x->config.multi_task)
        x_server_lock_enter();
    else
        ipc_disable();
}

static void x_step_unlock(x_t* x) {
    if(x->config.multi_task)
        x_server_lock_leave();
    else
        ipc_enable();
}

int xserver_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    (void)dev;
    (void)info;
    x_t* x = (x_t*)p;

    int res = -1;
    x_server_lock_enter();
    if(cmd == XWIN_CNTL_UPDATE_INFO) {
        res = xwin_update_info(fd, from_pid, in, out, x);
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
    win->frame_draw_ipc_id = -1; //no DRAW_FRAME pending (0 is a valid ipc id)
    win->fd = fd;
    win->from_pid = from_pid;
    win->from_main_pid = proc_getpid(from_pid);
    win->from_main_pid_uuid = proc_get_uuid(win->from_main_pid);
    x_server_lock_enter();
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

static int x_set_top(x_t* x, const char* name, proto_t* out) {
    xwin_t* win = x_get_win_by_name(x, name);
    PF->clear(out)->addi(out, -1);
    if(win != NULL) {
        if(win->xinfo != NULL && !win->xinfo->visible) {
            /*the app is minimized (hidden but alive): a dock click restores
              it. Push VISIBLE=1 directly instead of show_win - that helper
              also flips the XIM session state, which belongs to the input
              method window alone. The client's set_visible(true) repaints
              and asks for focus itself.*/
            xevent_t e;
            e.type = XEVT_WIN;
            e.value.window.event = XEVT_WIN_VISIBLE;
            e.value.window.v0 = 1;
            x_push_event(x, win, &e);
        }
        xwin_top(x, win);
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
        /*a fresh registration is a fresh peer: whatever the old one did to
          the breaker must not keep the new one locked out*/
        x->xwm_fail_streak = 0;
        x->xwm_down_ms = 0;
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_UNSET_XWM) {
        x_release_canvases(x, 0, NULL, -1);
        x->xwm_retained_decorations = false;
        x->xwm_pid = -1;
        x->xwm_changed = false;
        x->xwm_fail_streak = 0;
        x->xwm_down_ms = 0;
        x_dirty(x, -1);
    }
    else if(cmd == X_DCNTL_INPUT) {
        xevent_t ev;
        proto_read_to(in, &ev, sizeof(xevent_t));
        handle_input(x, from_pid, &ev);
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
        x_set_top(x, name, ret);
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

/*drop the vnc mirror mapping (daemon died or never answered); the paced
  probe re-attaches when a live vncd is back on /dev/vnc*/
static void x_vnc_close(x_t* x) {
    display_close(&x->vnc_display);
    memset(&x->vnc_display, 0, sizeof(display_t));
    x->vnc_display.fd = -1;
    x->vnc_g = NULL;
    x->vnc_active = false;
    x->vnc_pid = -1;
    x->vnc_uuid = 0;
}

/*vnc mirror step: probe /dev/vnc and, while attached, copy the frame just
  presented to the panel into vncd's pixel shm and flush it. Runs in the
  step main context with the server lock released, exactly like the panel
  flush above - a slow or dead vncd must never stall input delivery.*/
static void x_vnc_step(x_t* x, bool flushed) {
    if(x->vnc_active) {
        /*a respawned vncd owns new shm: drop the stale mapping*/
        if(proc_check_uuid(x->vnc_pid, x->vnc_uuid) != x->vnc_uuid) {
            slog("xserverd: /dev/vnc daemon went away, mirror detached\n");
            x_vnc_close(x);
            return;
        }
    }
    else {
        uint64_t now = kernel_tic_ms(0);
        if(now - x->vnc_probe_ms < X_VNC_PROBE_MS)
            return;
        x->vnc_probe_ms = now;
        int pid = dev_get_pid("/dev/vnc");
        if(pid <= 0)
            return;
        if(display_open("/dev/vnc", 0, &x->vnc_display) != 0)
            return;
        if(display_fetch_graph(&x->vnc_display) == NULL) {
            x_vnc_close(x);
            return;
        }
        /*vncd tolerates a torn read (its tile diff heals on the next
          flush), so drop the off-screen cache and blit straight into the
          pixel shm: one copy per mirrored frame instead of two*/
        if(x->vnc_display.cache_g != NULL) {
            graph_free(x->vnc_display.cache_g);
            x->vnc_display.cache_g = NULL;
        }
        x->vnc_g = x->vnc_display.g;
        x->vnc_pid = pid;
        x->vnc_uuid = proc_get_uuid(pid);
        x->vnc_active = true;
        x->vnc_mirror_req = true; /*push the current desktop right away*/
        slog("xserverd: mirroring display to /dev/vnc (%dx%d)\n",
                x->vnc_g->w, x->vnc_g->h);
    }

    if(!flushed && !x->vnc_mirror_req)
        return;
    x->vnc_mirror_req = false;

    /*mirror what actually reached the panel: display.g is the fb shm the
      flush just synced (displays[].g aliases the off-screen back buffer)*/
    graph_t* src = x->displays[x->current_display].display.g;
    if(src == NULL)
        return;
    int cw = src->w < x->vnc_g->w ? src->w : x->vnc_g->w;
    int ch = src->h < x->vnc_g->h ? src->h : x->vnc_g->h;
    if(cw <= 0 || ch <= 0)
        return;
    graph_blt(src, 0, 0, cw, ch, x->vnc_g, 0, 0, cw, ch);
    if(display_flush(&x->vnc_display, false) < 0)
        x_vnc_close(x); /*daemon died mid-frame: re-probe*/
}

int xserver_step(vdevice_t* dev, void* p) {
    (void)dev;
    x_t* x = (x_t*)p;


    /*pending xwm switch staged by X_DCNTL_SET_CONF (setup X pane): kill the
      old WM and spawn the new one here in the clean main context, the same
      rule as the mounted hook - never fork inside a hijacked IPC handler.
      Snapshot under the lock, then kill/fork outside it so the syscalls
      never stall input delivery. The new WM registers via X_DCNTL_SET_XWM,
      which revalidates every window's geometry on its own.*/
    if(x->xwm_spawn_pending) {
        char fname[FS_FULL_NAME_MAX];
        int old_pid = -1;
        x_step_lock(x);
        x->xwm_spawn_pending = false;
        memset(fname, 0, sizeof(fname));
        strncpy(fname, x->config.xwm_fname, FS_FULL_NAME_MAX-1);
        if(check_xwm(x))
            old_pid = x->xwm_pid;
        x->xwm_pid = -1;
        x->xwm_uuid = 0;
        x->xwm_changed = false;
        x->xwm_fail_streak = 0;
        x->xwm_down_ms = 0;
        x_dirty(x, -1);
        x_step_unlock(x);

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
                x_step_lock(x);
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
                x_step_unlock(x);
            }
        }
    }

    /*a new xwm took over: windows sized while the previous one was down
      hold a winr equal to their wsr (the fallback of get_xwm_win_space),
      which no decorated window can have. Re-fetch their geometry before
      anything gets drawn with it*/
    x_step_lock(x);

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
                                    &wsr_pre, &winr_pre) == 0) {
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

        /*breaker probe: while xwm is held down nothing issues DRAW_FRAME on
          its own (prepare skips it, the entry gate only collects), so a wedged
          xwm that comes back would never be noticed. Once per probe window,
          force one decorated window's ring dirty: the render path then issues
          a real bounded DRAW_FRAME whose answer either heals the breaker
          (xwm_draw_ok) or re-arms it (xwm_draw_failed resets the down clock).
          Drop the xwm mapping cache first - a respawned xwm has new shm.*/
        if(x->xwm_down_ms != 0 && check_xwm(x) &&
                (kernel_tic_ms(0) - x->xwm_down_ms) >= X_XWM_PROBE_MS) {
            xwin_t* probe = x->win_head;
            while(probe != NULL) {
                if(probe->ready && probe->xinfo != NULL &&
                        probe->xinfo->visible && !win_decoration_less(probe) &&
                        probe->frame_draw_ipc_id < 0)
                    break;
                probe = probe->next;
            }
            if(probe != NULL) {
                x_release_canvases(x, 0, NULL, -1);
                probe->dirty = true;
                probe->frame_dirty = true;
                probe->frame_full = true;
                x_repaint_req(x, probe->xinfo->display_index);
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

        check_wins(x);
        /*poll the shm UPDATE handshake flags: clients that painted since the
          last step are parked in proc_block_by(xinfo->win), so their ws_g is
          stable while we snapshot it. This replaces the old per-UPDATE IPC
          entirely - the server now runs strictly at its own fps regardless
          of how fast clients repaint (see x_poll_updates). While asleep this
          is skipped too, so blocked painters stay parked until wake.*/
        x_poll_updates(x);
        for(uint32_t i=0; i<DISP_MAX; i++) {
            x_display_t* display = &x->displays[i];
            if(!display->active)
                continue;
            x_repaint(x, i);
        }
    }

    x_step_unlock(x);

    /*the flush is a plain outbound IPC to the fb daemon and touches no
      window state, so it runs with the server lock released. It waits for
      the daemon to finish pushing: display_flush syncs the back buffer into
      the fb shm and the daemon reads that shm for the panel, so the sync
      must not race an in-flight push (tearing/flicker, seen on real panels
      like raspix whose framebuffer is scanned out continuously).*/
    bool flushed = false;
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
            display_flush(&display->display, true);
            display->flush_inflight = false;
            display->pending_flush = false;
            flushed = true;
        }
    }

    /*vnc mirror: same lock-free main context as the panel flush; also
      picks up cursor-only frames presented by the input fast path*/
    x_vnc_step(x, flushed);

    /*asleep: the black frame (if any) was just flushed above; nothing
      composites or flushes until wake, so idle at a coarse cadence that
      still answers the wake command promptly. The power key is polled by
      powerd independently of this loop, so wake never depends on it.*/
    if(x->sleeping) {
        usleep(X_SLEEP_STEP_MS*1000);
        return 0;
    }

    /*a window drag tracks the pointer: pace tighter than the frame fps
      while one is active, so the drag frame doesn't lag a whole frame
      period behind*/
    uint32_t fps = x->config.fps > 0 ? x->config.fps : 30;
    uint64_t period_us = 1000000ULL / fps;
    if(x->current.win_drag != NULL && x->current.drag_state != 0)
        period_us = X_DRAG_STEP_MS * 1000ULL;

    /* Pace against an absolute microsecond deadline: the old ms-quantized
      gap calculation drifted the server above its configured fps (the
      final presentation cap). Missed slots are dropped, never caught up
      with a burst, so the scanout update rate never exceeds config.fps.*/
    uint64_t now_us = 0;
    if(kernel_tic(NULL, &now_us) == 0) {
        if(x->next_step_us == 0 ||
                x->next_step_us + period_us * 4ULL < now_us)
            x->next_step_us = now_us;
        uint64_t next = x->next_step_us + period_us;
        if(next > now_us) {
            x->next_step_us = next;
            usleep((useconds_t)(next - now_us));
        }
        else {
            /* already past the next slot: start the next step immediately
               rather than sleeping another full period (which would halve
               the frame rate whenever a step overruns) */
            x->next_step_us = now_us;
        }
    }
    return 0;
}
