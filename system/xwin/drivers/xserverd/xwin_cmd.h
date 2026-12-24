#ifndef XWIN_CMD_H
#define XWIN_CMD_H

/*handlers for the X protocol requests (fcntl/dev_cntl commands):
  window geometry, themes, desktop space and xwm interplay*/

#include "xserver.h"

int xwin_update_info(int fd, int from_pid, proto_t* in, proto_t* out, x_t* x);
int do_xwin_top(int fd, int from_pid, x_t* x);
int do_xwin_try_focus(int fd, int from_pid, x_t* x);
int do_xwin_set_busy(int fd, int from_pid, proto_t* in, x_t* x);
/*arm/release the persistent popup pointer grab (XWIN_CNTL_GRAB_MOUSE)*/
int do_xwin_grab_mouse(int fd, int from_pid, proto_t* in, x_t* x);
int x_win_space(x_t* x, proto_t* in, proto_t* out);
int xwin_call_xim(x_t* x, proto_t* in, proto_t* out);

/*the xwm's minimum workspace size for a window (100x100 fallback when xwm
  is down); used by the update path clamp and the left-corner resize commit*/
void x_get_min_size(x_t* x, xwin_t* win, int *w, int* h);

/*Query every /dev/keyb* daemon for a physical-keyboard connection.
  Tri-state: 1 a keyboard is definitively attached, 0 definitively none,
  -1 the query failed (unknown). A -1 MUST be treated as "keep previous
  state", never as a disconnect, so a transient IPC failure under load
  cannot pop the XIM while a keyboard is still attached. Issues bounded
  dev_cmd round-trips, so the caller must run it OUTSIDE the server lock.*/
int x_probe_keyboard_connected(void);

/*theme handling*/
int x_dev_load_theme(x_t* x, proto_t* in, proto_t* out);
int x_dev_get_theme(x_t* x, proto_t* in, proto_t* out);
int x_dev_set_theme(x_t* x, proto_t* in, proto_t* out);
int x_dev_load_xwm_theme(x_t* x, proto_t* in, proto_t* out);
int x_dev_get_xwm_theme(x_t* x, proto_t* in, proto_t* out);
int x_dev_set_xwm_theme(x_t* x, proto_t* in, proto_t* out);

/*setup X pane: read / persist the x.json server config (the session user
  cannot write /etc/x/x.json, so the server does it). Theme and xwm apply
  live; hidpi / hidpi_scale / logo / fps_async on the next restart.*/
int x_dev_get_conf(x_t* x, proto_t* out);
int x_dev_set_conf(x_t* x, proto_t* in, proto_t* out);

/*desktop space queries*/
int x_get_desktop_space(x_t* x, proto_t* in, proto_t* out);
int x_set_desktop_space(x_t* x, proto_t* in, proto_t* out);

/*refetch window geometry from xwm and rebuild the frame buffer when
  winr went stale (xwm restart/theme change fallback)*/
void xwin_revalidate_geometry(x_t* x, xwin_t* win);

/*the UPDATE_INFO geometry/canvas refresh core: recomputes wsr/winr against
  the current xwm theme, rebuilds canvases when sizes moved, refetches frame
  areas and marks the ring dirty. Returns 0 when the window was refreshed.
  Callers push XEVT_WIN_REPAINT + update_theme afterwards so clients remap.*/
int xwin_apply_geometry(x_t* x, xwin_t* win, uint8_t type,
        const grect_t* wsr_pre, const grect_t* winr_pre, uint32_t old_state);

#endif
