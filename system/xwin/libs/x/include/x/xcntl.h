#ifndef XCNTL_H
#define XCNTL_H

#include <ewoksys/ewokdef.h>
#include <graph/graph.h>

#ifdef __cplusplus
extern "C" {
#endif


enum {
	XWIN_CNTL_NONE = 0,
	XWIN_CNTL_NEW,
	XWIN_CNTL_UPDATE,
	XWIN_CNTL_UPDATE_INFO,
	XWIN_CNTL_WORK_SPACE,
	XWIN_CNTL_CALL_XIM,
	XWIN_CNTL_TOP,
	XWIN_CNTL_TRY_FOCUS,
	XWIN_CNTL_SET_BUSY,
	/*persistent pointer grab: while held, every mouse event routes to the
	  grabbing window regardless of what the cursor is physically over, until
	  the same window releases it. This is the popup-menu grab Qt needs (see
	  QPlatformWindow::setMouseGrabEnabled); it outlives a single button press,
	  unlike the implicit mouse_grab the server arms on a client-area press.*/
	XWIN_CNTL_GRAB_MOUSE,
	/* Signed ASCII letter. Positive registers Ctrl+Alt+letter, negative
	   unregisters it. The owner is the window, not the process. */
	XWIN_CNTL_SHORTCUT
};

/* Reserved IM value range above Unicode. key_code retains the physical key. */
#define X_SHORTCUT_BASE 0x110000

enum {
	X_DCNTL_GET_INFO = 0,
	X_DCNTL_GET_DISP_NUM,
	X_DCNTL_SET_XWM,
	X_DCNTL_UNSET_XWM,
	X_DCNTL_INPUT,
	X_DCNTL_GET_EVT,
	X_DCNTL_QUIT,
	X_DCNTL_SET_TOP,
	X_DCNTL_GET_DESKTOP_SPACE,
	X_DCNTL_SET_DESKTOP_SPACE,
	X_DCNTL_LOAD_THEME,
	X_DCNTL_GET_THEME,
	X_DCNTL_SET_THEME,
	X_DCNTL_LOAD_XWM_THEME,
	X_DCNTL_GET_XWM_THEME,
	X_DCNTL_SET_XWM_THEME,
	X_DCNTL_SHOW_CURSOR,
	X_DCNTL_NEXT_FOCUS,
	X_DCNTL_CLOSE_FOCUS,
	X_DCNTL_LAUNCHER,
	X_DCNTL_GET_EVT_NODE,
	/*query the global pointer position (three ints: validity marker 1,
	  then x, y in desktop pixels).  Mouse events are routed only to the
	  window under the pointer, so a client that needs the position while
	  the pointer is elsewhere (the NX11 XQueryPointer poll, classic xeyes)
	  asks for it here instead.  An old server returns an empty proto, so
	  the marker lets the client fall back instead of reading (0,0).*/
	X_DCNTL_GET_POINTER,
	/*setup X pane: read / persist the x.json server config. SET_CONF must
	  run inside xserverd (uid sys): /etc/x/x.json is staged daemon-writable
	  and the session user's setup app has no W permission on it. Theme and
	  xwm apply live; hidpi / hidpi_scale / logo / fps_async take effect on
	  the next server restart. GET_CONF replies a validity marker 1 then
	  x_conf_info_t, so an old server's empty reply is detectable.*/
	X_DCNTL_GET_CONF,
	X_DCNTL_SET_CONF,
	X_DCNTL_SPACE, /* input -1 queries, 0..3 switches, output active index */
	X_DCNTL_DOCK_TILES /* launcher supplies a sequence of xdock_tile_t */
};

/*config snapshot exchanged over X_DCNTL_GET_CONF / X_DCNTL_SET_CONF.
  Field sizes mirror THEME_NAME_MAX (xtheme.h) and FS_FULL_NAME_MAX
  (fsinfo.h) without pulling those headers into every xcntl.h consumer.*/
typedef struct {
	char theme[64];
	char xwm[512];  /*bare name (resolved under /sbin/x/xwm) or full path; empty = none*/
	char logo[512];
	bool hidpi;
	float hidpi_scale;
	bool fps_async;
} x_conf_info_t;

enum {
	XWIN_STATE_NORMAL = 0,
	XWIN_STATE_MAX,
	XWIN_STATE_MIN
};

#define X_SPACE_COUNT 4
#define X_BAR_SEARCH (X_SHORTCUT_BASE + 256)
#define X_BAR_SPACE (X_SHORTCUT_BASE + 257)

#define X_UPDATE_REBUILD 0x1
#define X_UPDATE_REFRESH 0x2

#define XWIN_STYLE_NORMAL         0x0
#define XWIN_STYLE_NO_FRAME       0x0001 //no border ring and no shadow; title/buttons kept unless NO_TITLE
#define XWIN_STYLE_NO_TITLE       0x0002 //no title bar and no window buttons
#define XWIN_STYLE_NO_RESIZE      0x0004
#define XWIN_STYLE_LAZY           0x0008 //ignore all event
#define XWIN_STYLE_NO_FOCUS       0x0010
#define XWIN_STYLE_SYSTOP         0x0020
#define XWIN_STYLE_SYSBOTTOM      0x0040
#define XWIN_STYLE_XIM            0x0080
#define XWIN_STYLE_LAUNCHER       0x0100
#define XWIN_STYLE_PROMPT         0x0200 //prompt win
#define XWIN_STYLE_NO_BG_EFFECT   0x0400
#define XWIN_STYLE_MAX            0x0800
#define XWIN_STYLE_NO_WS_EFFECT   0x1000
#define XWIN_STYLE_SPACE_POPUP    0x4000 //reusable transient owned by the desktop shell
#define XWIN_STYLE_FROST          0x2000 //blur behind the alpha silhouette of a sprite

#define XWIN_STYLE_SPRITE         (XWIN_STYLE_NO_FRAME | XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_BG_EFFECT | XWIN_STYLE_NO_WS_EFFECT)

#define XWIN_TITLE_MAX 32
#define X_APP_NAME_MAX 128
#define X_DOCK_MAX 128
typedef struct {
	char command[X_APP_NAME_MAX];
	grect_t rect; /* relative to launcher workspace */
} xdock_tile_t;

typedef struct {
	ewokos_addr_t win;
	int32_t  ws_g_shm_id;
	int32_t  frame_g_shm_id;
	uint32_t display_index;
	uint32_t style;
	uint32_t state;

	bool update_theme;
	bool visible;
	bool is_main;
	bool alpha;
	bool focused;
	bool hide_cursor;
	grect_t wsr; //workspace rect
	grect_t winr; //window rect
	char title[XWIN_TITLE_MAX];
	char name[X_APP_NAME_MAX];

	/*shm-based UPDATE handshake (replaces the XWIN_CNTL_UPDATE IPC fast
	  path). Client paints into ws_g, publishes its calling thread pid into
	  update_pid, issues a full memory barrier, then sets update_requested=1
	  and blocks on token=xinfo->win. Server polls the flag from loop_step at
	  its own fps, composites ws_g straight onto the scan-out (the parked
	  client cannot be writing it), then clears the flag and wakes update_pid.
	  update_pid must be the CURRENT THREAD pid (thread_get_id,
	  not getpid: getpid returns the root task pid, and proc_wakeup_by
	  targets one specific proc entry, so waking the wrong thread would
	  leave the blocked painter stuck). Both fields are volatile and the
	  barrier pairs with __sync_synchronize on ARM (dmb ish) so the server
	  never sees update_requested=1 with a stale ws_g.*/
	volatile uint32_t update_requested;
	volatile int32_t  update_pid; /* -1 idle, tid for wakeup_by, -2-tid for PX_PRESENT */

	/*fps_async double-buffering (x.json "fps_async":1). The server allocates a
	  second workspace buffer ws_g2 (graph_new_shm) and publishes its shm id here.
	  The client render target is ALWAYS ws_g (never alternated): framebuffer-style
	  clients such as the SDL2 ewokos backend cache the pixel pointer handed back at
	  window-create time and blit every frame into that one fixed buffer, so the
	  render target must stay stable. The "flip" is therefore an explicit copy the
	  client does in xwin_repaint: only when the server has consumed the previous
	  submission (update_requested==0) does it blit ws_g -> ws_g2, set front_index=1
	  and update_requested=1 - all without blocking, so the client keeps its own fps.
	  The server composites ws_g[front_index] (= ws_g2) straight onto the scan-out at
	  its own fps and clears update_requested only AFTER that blit, so ws_g2 is stable
	  while the server reads it and the client can keep painting ws_g without tearing.
	  front_index selects the server's composite source (1 => ws_g2); back_index is
	  reserved and stays 0 (the client always renders ws_g).*/
	bool fps_async;
	/*Client-requested synchronous presents.  This is an input hint consumed
	  during every workspace rebuild; fps_async remains the server's effective
	  mode and is still published for existing clients.  Fullscreen GPU clients
	  use this to avoid allocating a second display-sized handoff canvas when
	  they are launched alongside the desktop or an xterm.*/
	bool fps_async_force_sync;
	int32_t ws_g2_shm_id;
	volatile uint32_t back_index;
	volatile uint32_t front_index;

	/*the shm id of the canvas the compositor reads this window's workspace
	  from, published so xwm blends decorations over the SAME pixels instead of
	  a second copy. It used to name a private server-owned snapshot taken on
	  every accepted frame; that snapshot is gone - the compositor now reads the
	  buffer the client published into, so this names that buffer instead (ws_g
	  in the blocking handshake, ws_g[front_index] in fps_async mode) and the
	  server republishes it on every accept. xwm is only ever handed it while
	  the client is parked or idle (see painting), so it still never samples a
	  half-drawn frame.*/
	int32_t ws_g_buffer_shm_id;

	/*"the client may be writing into the buffer the compositor reads". The
	  compositor no longer keeps a private snapshot: it composites straight out
	  of the client's own canvas, so it needs to know when that canvas is
	  mid-frame. libx owns this flag and brackets both client styles with it:
	  - on_repaint apps draw inside xwin_repaint, so the flag is set on entry
	    and cleared (with a barrier) right before update_requested is published;
	  - framebuffer-style apps (the SDL2 backend) draw into the surface between
	    two presents, so the flag is also set the moment the server releases a
	    parked painter and stays set until their next present clears it.
	  In fps_async mode the compositor reads ws_g2, which only the handoff copy
	  writes, so there the flag brackets just that blit.
	  A client that goes idle after its last frame never clears it, so the
	  server bounds the wait (X_PAINT_TIMEOUT_MS) rather than stalling.*/
	volatile uint32_t painting;

	/*Geometry handoff (server-exclusive geometry writes). The client used to
	  write the live wsr/state directly before issuing UPDATE_INFO, so a resize
	  or move published new geometry into shared memory while the compositor - a
	  separate process the ipc_disable barrier does not fence out of the shm -
	  could still read it against a stale winr/buffer, drawing the frame at the
	  wrong offset or under-copying the workspace (tearing). Instead the client
	  now stages the new workspace rect into wsr_pending (and, for max/restore,
	  the new state into state_pending), raises geom_pending behind a release
	  barrier, then issues UPDATE_INFO. The server consumes the pending geometry
	  at the very start of xwin_update_info, under x_server_lock, before it
	  recomputes winr and rebuilds the buffers, so live geometry and the matching
	  buffers only ever change together inside the lock. The compositor never
	  reads these fields. geom_pending is written last by the client and read +
	  cleared first by the server, both bracketed by __sync_synchronize.*/
	grect_t wsr_pending;
	uint32_t state_pending;
	volatile uint32_t geom_pending;

	/*Per-DRAW_FRAME hints from xserverd to the xwm. These are NOT persistent
	window state: the server publishes them as extra ints on the DRAW_FRAME
	IPC and libs/x/src/xwm.c writes them onto its OWN stack copy of xinfo_t
	before handing it to the decoration callbacks, so the values living in the
	client-shared segment are never read. Keeping them in xinfo_t is just the
	cheap channel to reach a WM callback without changing every callback's
	signature.

	backdrop_unchanged: the desktop_g (window-local backdrop) sent with this
	DRAW_FRAME is byte-identical to the one sent the last time this window was
	drawn - nothing below it repainted, it did not move and the display is not
	dirty. A frosted WM (MisaWM) can then skip the whole-window memcmp it would
	otherwise run every frame to rediscover that the frost cache still matches.

	corners_only: the ONLY thing that changed since the last full frame draw is
	this window's own workspace content; focus, placement, theme, backdrop and
everything below are all unchanged. The decoration ring already sitting in
	frame_g is therefore still valid and is NOT cleared, so the WM only has to
	re-cut the rounded corners that the fresh workspace blit overwrote. Only
	sent to a WM that registers retained_decorations, for a rounded theme
	(round > 0) - the glass model that honours content_only, with or without
	blur; WMs that redraw their ring every frame never see it.*/
	bool backdrop_unchanged;
	bool corners_only;

	/*Client-published workspace damage, in ws coordinates. libx latches it
	  from xwin_set_damage and publishes it with the frame (written before the
	  update_requested release barrier), so the compositor may rebuild and
	  blend only that band instead of the whole window - but only while
	  everything the full-frame blend depends on is unchanged (see draw_win's
	  band gate). The server clears ws_damage_valid once it consumed the hint,
	  so a stale rect can never shrink a later frame. Clients that never stage
	  damage leave valid 0 and keep the full-frame path.*/
	grect_t ws_damage;
	volatile uint32_t ws_damage_valid;
} xinfo_t;

/* Optional trailer of the client-allocated xinfo shared segment only.
 * Never part of the WM's xinfo_t IPC copy. Old servers consume the
 * nonzero valid flag and ws_damage bounding box as before. */
#define X_DAMAGE_MAX 16
#define X_DAMAGE_LIST 0x58444D31u
typedef struct {
    uint32_t version, count;
    grect_t rects[X_DAMAGE_MAX];
} xdamage_t;

typedef struct {
	int32_t id;
	uint32_t fps;
	int32_t g_shm_id;
	gsize_t size;
} xscreen_info_t;

#ifdef __cplusplus
}
#endif

#endif
