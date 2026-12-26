#ifndef XWIN_H
#define XWIN_H

#include <graph/graph.h>
#include <x/xcntl.h>
#include <x/xevent.h>
#include <pthread.h>
#include <x/x.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct st_xwin {
	x_t* x;
	int fd;
	void* data;

	void* ws_g_shm;
	int32_t ws_g_shm_id;
	void* ws_g2_shm;   //second render buffer attach (fps_async double-buffering)
	int32_t ws_g2_shm_id;
	int32_t xinfo_shm_id;
	xinfo_t *xinfo;
	xinfo_t xinfo_prev; //for backup the state before fullscreen/min/max.
	pthread_mutex_t painting_lock;

	/*fps_async only: a present was skipped because the server still owned the
	  handoff buffer (update_requested != 0). ws_g already holds the complete
	  frame and the widget layer has consumed its dirty state by then, so the
	  flip has to be retried from the event loop - otherwise that picture never
	  reaches ws_g2, front_index stays 0, the window never becomes ready on the
	  server and simply stays invisible. present_ws_g_id is the ws_g the frame
	  was rendered into: a rebuild publishes a new id and drops the pending
	  frame with it, since ws_g was reallocated and cleared.*/
	bool present_pending;
	int32_t present_ws_g_id;
	/* Set by an on_repaint callback that copied its finished frame directly
	   into ws_g2.  xwin_repaint then skips the redundant ws_g -> ws_g2 copy. */
	bool present_direct;
	/* A direct-present frame leaves ws_g stale.  Async repaint retries must
	   not copy that stale workspace over the newer ws_g2 frame. */
	bool direct_frame_valid;

	/*Damage staged by xwin_set_damage since the last publish (ws coords).
	  The rect is the union of every area redrawn into ws_g since the frame
	  the server currently holds, so presents skipped while the server owned
	  the handoff buffer keep accumulating and the retry publishes the whole
	  union. damage_full overrides any partial rect. damage_ws_g_id pins the
	  staging to the canvas it describes: a workspace rebuild invalidates it
	  and the next publish falls back to the full frame. All under
	  painting_lock.*/
	bool damage_staged;
	bool damage_full;
	grect_t damage_rect;
	int32_t damage_ws_g_id;

	/*xwin_set_alpha was called while on_repaint was running. The flag itself is
	  already in xinfo, but the server notify is latched here and issued once the
	  callback returns: UPDATE_INFO mid-frame can escalate to a buffer rebuild
	  while the app still holds a live graph_t into ws_g.*/
	bool in_repaint;
	bool alpha_refresh_pending;

	bool (*on_close)(struct st_xwin* xwin);
	void (*on_min)(struct st_xwin* xwin);
	void (*on_resize)(struct st_xwin* xwin);
	void (*on_move)(struct st_xwin* xwin);
	void (*on_focus)(struct st_xwin* xwin);
	void (*on_unfocus)(struct st_xwin* xwin);
	void (*on_show)(struct st_xwin* xwin);
	void (*on_hide)(struct st_xwin* xwin);
	void (*on_update_theme)(struct st_xwin* xwin);
	void (*on_repaint)(struct st_xwin* xwin, graph_t* g);
	void (*on_reorg)(struct st_xwin* xwin);
	void (*on_event)(struct st_xwin* xwin, xevent_t* ev);

	struct st_xwin* reg_next; //process-wide registry link (xwin_open/xwin_close)

	/*thread id currently inside xwin_repaint (holding painting_lock), -1 when
	  none. A repaint requested from the paint-context on_resize callback must
	  not re-enter the non-recursive painting_lock (self-deadlock); the wrapper
	  defers it to the event loop via xwin_repaint_req instead.
	  APPENDED AT THE END: inserting mid-struct shifts every field after it
	  (notably the on_* callbacks) and silently breaks prebuilt libx++/widget++
	  objects that were compiled against the old layout.*/
	int32_t repaint_tid;
} xwin_t;

xwin_t*  xwin_open(x_t* xp, int32_t disp_index, int x, int y, int w, int h, const char* title, int style);
xwin_t*  xwin_find_by_handle(ewokos_addr_t handle);
void     xwin_close(xwin_t* xwin);
void     xwin_destroy(xwin_t* xwin);
int      xwin_set_visible(xwin_t* xwin, bool visible);
int      xwin_top(xwin_t* xwin);
void     xwin_set_alpha(xwin_t* xwin, bool alpha);
void     xwin_repaint(xwin_t* xwin);
/*Stage the damage just rendered into the workspace (ws coordinates); NULL
  means the whole frame changed. Successive calls union until the next
  publish. Meant to be called from on_repaint (painting_lock held). The
  compositor uses it to shrink its recomposite to the damaged band.*/
void     xwin_set_damage(xwin_t* xwin, const grect_t* r);
graph_t* xwin_fetch_graph(xwin_t* xwin, graph_t* g);
/* Publish a finished source graph directly into the fps_async handoff buffer.
   The caller must be inside on_repaint (and therefore hold painting_lock). */
int      xwin_present_direct(xwin_t* xwin, graph_t* src);
void     xwin_repaint_req(xwin_t* xwin);
int      xwin_max(xwin_t* xwin);
int      xwin_fullscreen(xwin_t* xwin);
int      xwin_resize(xwin_t* xwin, int dw, int dh);
int      xwin_resize_to(xwin_t* xwin, int w, int h);
int      xwin_move(xwin_t* xwin, int dx, int dy);
int      xwin_move_to(xwin_t* xwin, int x, int y);
int      xwin_set_display(xwin_t* xwin, uint32_t display_index);
int      xwin_call_xim(xwin_t* xwin, bool show);
int      xwin_event_handle(xwin_t* xwin, xevent_t* ev);
gpos_t   xwin_get_inside_pos(xwin_t* xwin, int32_t x, int32_t y);
gpos_t   xwin_get_screen_pos(xwin_t* xwin, int32_t x, int32_t y);
void     xwin_busy(xwin_t* xwin, bool busy);
/*persistent popup pointer grab: while held, the server routes every mouse
  event straight to this window regardless of what the cursor is physically
  over, until the same window releases it. This is the pointer-grab semantics
  Qt's popup menus need (see QPlatformWindow::setMouseGrabEnabled and the
  server's XWIN_CNTL_GRAB_MOUSE). Returns 0 on success, -1 if the window is
  gone or was not visible when arming.*/
int      xwin_grab_mouse(xwin_t* xwin, bool grab);
void     xwin_hide_cursor(xwin_t* xwin, bool hide);
/*retry fps_async presents that had to be skipped because the server was still
  reading the handoff buffer. Cheap no-op when nothing is pending; meant to be
  called once per iteration of the event loop (x_run does it).*/
void     xwin_retry_pending_presents(void);
/*whether any window of this process still owes the server a skipped present.
  An event loop must not park without a timeout while this is true: nothing
  but the next xwin_retry_pending_presents() call will ever publish that frame.*/
bool     xwin_present_pending(void);

#ifdef __cplusplus
}
#endif

#endif
