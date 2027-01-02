#ifndef XSERVER_H
#define XSERVER_H

#include <stdio.h>
#include <stdlib.h>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <display/display.h>
#include <x/xcntl.h>
#include <x/xevent.h>
#include <x/xtheme.h>
#include <x/xwm.h>
#include <ewoksys/vdevice.h>
#include <displayman/displayman.h>
#include "cursor.h"
#include "xevtpool.h"

/* a window stuck !ready (client stalled behind the input IPC storm after
   a resize/rebuild, or an fps_async present the client dropped because the
   server still owned the handoff buffer) must not throttle the whole display
   forever: once it has been stuck this long the repaint proceeds without it.
   The composite loop skips !ready windows, so its area simply shows what is
   below until the client catches up with its next UPDATE. The same budget
   paces x_poll_updates asking such a window for its picture again. */
#define X_NOT_READY_TIMEOUT_MS 500

/* wall-clock budget for EVERY xserverd -> xwm call. xwm is a separate
   single-task daemon: a slow or wedged handler (GPU wait, a bug, a deadlock
   cycle) must never park xserverd - and with it input and every client -
   indefinitely, so no call into it uses the unbounded ipc_call/ipc_call_wait.
   ipc_call_bounded gives up after this budget and the caller degrades: the
   render path defers the window untouched (last complete frame stays on the
   panel) and retries next step. Normal draws answer in well under a
   millisecond; the budget only fires on a genuinely stuck peer. */
#define X_XWM_CALL_BUDGET_US 80000

/* structural queries (win space / frame areas / min size / theme hand-over)
   are rare, client-blocking, and have visible fallbacks (undecorated
   geometry, zeroed hit areas): a busy-but-alive xwm must answer them, not
   trigger a resize jump. They queue behind at most one in-flight render, so
   a wider budget still bounds a wedged peer while never firing under load. */
#define X_XWM_STRUCT_BUDGET_US 250000

/*circuit breaker: bounding every single call is not enough on its own - a
  LIVE but permanently wedged xwm (spinning handler, lost wakeup, deadlock
  cycle) fails every budget, and a render path that defers the window on
  each failure re-arms forever: nothing composites, clients never get their
  buffers back, and X freezes exactly as if the calls were unbounded. After
  this many consecutive DRAW_FRAME failures the compositor declares xwm
  unresponsive and degrades exactly like a dead one (retained decoration
  rings, undecorated fallbacks, clients released), then probes once per
  X_XWM_PROBE_MS; any successful call restores full service. Transient
  slowness never trips it: one answered draw resets the streak. */
#define X_XWM_FAIL_LIMIT 6
#define X_XWM_PROBE_MS 2000

/* cadence for probing /dev/vnc (projects/vncd, the VNC display-mirror +
   remote-input driver): while absent the probe is one paced vfs lookup;
   once attached every presented frame is mirrored into its framebuffer. */
#define X_VNC_PROBE_MS 2000

/* cadence for probing every /dev/keyb* daemon for a physical-keyboard
   connection: while one is attached the on-screen XIM stays hidden. The
   probe issues bounded dev_cmd round-trips, so it is paced well above the
   frame rate and only runs once an XIM window has registered. */
#define XIM_KBD_POLL_MS 1000

/* step cadence while the display is asleep: compositing and input are
   paused, so the loop only needs to stay responsive to the wake command
   (the power key itself is polled by powerd, outside this process). */
#define X_SLEEP_STEP_MS 100

enum {
	X_win_DRAG_MOVE = 1,
	X_win_DRAG_RESIZE,
	X_win_DRAG_RESIZE_LEFT
};

typedef struct st_xwin {
	int fd;
	int from_pid; 
	int from_main_pid; //main proc pid
	uint32_t from_main_pid_uuid;

	graph_t* ws_g; //workspace graph, owns its shm canvas (graph_new_shm)
	graph_t* ws_g2; //second workspace graph for fps_async double-buffering (graph_new_shm), NULL when fps_async=0
	graph_t* frame_g; //frame graph, owns its shm canvas (graph_new_shm)
	/*clean snapshot of everything below this window, in window-local coords,
	  maintained by the compositor whenever something below repaints. Handed
	  to xwm as the DRAW_FRAME desktop graph when the theme asks for a blurred
	  (frosted) frame, so xwm never has to sample its own output. NULL unless
	  the theme enables frame_blur.*/
	graph_t* backdrop;
	bool backdrop_valid;
	grect_t backdrop_rect;
	grect_t backdrop_visible;
	uint32_t backdrop_generation;
	uint32_t backdrop_drawn_generation;

	xinfo_t* xinfo;
	bool dirty;
	bool ready;
	bool frame_dirty;
	/*frame_dirty says the frame has to be drawn again; frame_full says WHY: it
	is set whenever something the decoration itself depends on changed - focus,
	placement, theme, a frame_g rebuild, the desktop or a window below. It stays
	clear when frame_dirty was raised purely by this window's own workspace
	content changing (the frame_cuts_ws path in win_dirty). draw_win uses the
	difference to let a frosted WM keep its still-valid decoration ring and only
	re-cut the rounded corners (see prepare_win_content's corners_only). Reset
	together with frame_dirty at the end of draw_win.*/
	bool frame_full;
	/*frame region (FRAME_R_* + 1, 0 = none) the pointer is currently holding
	  down on this window's decoration: buttons and title render a pressed
	  look while it is set, and the release clears it. Stored biased by one
	  because FRAME_R_TITLE is 0 and xwin_t starts zeroed.*/
	int8_t frame_pressed;
	/*the title currently baked into the decoration ring of frame_g. A client
	  rewrites xinfo->title in place and only asks for a plain repaint, so a
	  title change reaches the server as content-only damage (frame_dirty with
	  frame_full clear) - which corners_only would pass over, freezing the title
	  bar on the old text. win_mark_frame_dirty compares against this snapshot
	  and upgrades to a full redraw when it differs.*/
	char last_title[XWIN_TITLE_MAX];
	/*the shadow bands of this window already sit blended on the display:
	  blending them again would darken them further, so they only get
	  blended again after what is below them was repainted*/
	bool shadow_valid;
	grect_t shadow_rect; //winr the shadow bands were blended for
	/*set by draw_win when the pass just finished left the window's
	  translucent decoration (shadow bands, and for alpha frames the corner
	  crescents) untouched on the display: those pixels still carry the
	  blend of the windows above, so refresh_shadows_above must keep its
	  backdrop capture and its re-blend out of them or alpha stacks on
	  alpha until the strips turn black*/
	bool bands_kept;
	bool dirty_mark;
	bool busy;

	/*tic (ms) when this window was last seen visible and !ready; 0 while
	  ready. all_win_ready() stops throttling repaints for the whole
	  display once a window has been stuck past X_NOT_READY_TIMEOUT_MS.*/
	uint64_t not_ready_ms;

	/*tic (ms) since the compositor first found xinfo->painting set; 0 while
	  the canvas is readable. A client that goes idle after its last frame
	  never clears painting, so win_src_stable() stops waiting once this
	  passes X_PAINT_TIMEOUT_MS.*/
	uint64_t paint_ms;

	/*tic (ms) since a frame was accepted but not yet composited; 0 when no
	  accept is outstanding. The client is parked (blocking) or locked out of
	  its handoff buffer (fps_async) for that whole time, so x_poll_updates
	  releases it once this passes X_ACCEPT_TIMEOUT_MS.*/
	uint64_t accept_ms;

	/*tic (ms) of the last XEVT_WIN_REPAINT sent to a window that never became
	  ready; 0 while none is outstanding. Bounds how often x_poll_updates asks
	  such a window for its picture again.*/
	uint64_t repaint_req_ms;

	/*the hit-test areas below describe the CURRENT winr. Cleared whenever xwm
	  refused GET_FRAME_AREAS: they are absolute screen rects derived from
	  winr, so keeping the previous set would leave the close/min/max/resize
	  tests describing the old, smaller frame - they land inside the workspace
	  after a resize. xwin_revalidate_geometry retries until this is true.*/
	bool frame_areas_valid;

	/*the last DRAW_FRAME into xwm timed out or was refused while xwm is
	  alive: the decoration ring was cleared but never repainted, so
	  draw_win defers the whole window (dirty flags kept, back buffer
	  untouched) and retries on the next step instead of flashing an
	  undecorated composite. Cleared once a draw completes or xwm dies.*/
	bool frame_draw_failed;

	/*DRAW_FRAME handed to xwm but not answered within the budget. The
	  request stays in flight (xwm may still serve it), so its id is kept:
	  the next steps collect the reply with ipc_reply_try before issuing a
	  new draw, and no new DRAW_FRAME goes out while one is pending - a late
	  write into frame_g must never race the composite, and stacked requests
	  would each carry a backdrop shm that may be long recycled.*/
	int frame_draw_ipc_id; //-1 = none pending

	grect_t r_title;
	grect_t r_close;
	grect_t r_min;
	grect_t r_max;
	grect_t r_resize;
	grect_t r_resize_left;

	struct st_xwin *next;
	struct st_xwin *prev;
} xwin_t;

typedef struct {
	xwin_t* win_drag; //moving or resizing;
	/*implicit pointer grab: the window a client-area button press went to
	  keeps receiving DRAG/UP events until release, wherever the cursor is.
	  Without it a drag that leaves the window (Qt toolbar undock, scrollbar
	  pull past the edge) loses the event stream and never sees the release.*/
	xwin_t* mouse_grab;
	/*persistent popup pointer grab, armed by XWIN_CNTL_GRAB_MOUSE and held for
	  the whole life of a popup rather than a single button press. While it is
	  set every mouse event is delivered to the grabbing window raw - no frame
	  hit-test, no drag arming, no focus change - regardless of what the cursor
	  is physically over. This is the pointer-grab semantics Qt's popup menus
	  need (QPlatformWindow::setMouseGrabEnabled): Qt redirects the raw global
	  coordinate stream to the topmost popup itself and closes the cascade on a
	  press outside it. Outranks win_drag and mouse_grab; the owner releases it
	  explicitly, and it is dropped when the owner is deleted or hidden.*/
	xwin_t* popup_grab;
	/*multi-touch contact grab: armed when a frame with two or more active
	  contacts presses into a window, held until every finger lifts so the
	  whole gesture (moves, staggered releases) stays with the window the
	  first press landed on. Raw XEVT_TOUCH_MT frames go to it untouched;
	  the cursor is never moved by them. Dropped when the owner is deleted
	  or hidden, like popup_grab.*/
	xwin_t* mt_grab;
	bool mt_session;    /*a multi-contact gesture is in progress (2+ fingers
	                      landed); single-finger mouse synthesis stays off
	                      until every finger lifts again*/
	bool mt_synth_down; /*single-finger compat LEFT press is currently down*/
	uint64_t mt_synth_ms; /*tic (ms) of that press, for the drag hold gate*/
	bool mt_no_click;   /*the synthetic UP in flight cancels the press (a
	                      second finger landed): it must not turn into
	                      a CLICK*/
	/*contact ids currently down, one bit per id. MT frames carry only the
	  contact EDGES of the moment (a stationary finger is absent), so the
	  down set must be tracked across frames: "every finger lifted" means
	  this mask is empty, not that the current frame has no live entry.*/
	uint32_t mt_active_mask;
	bool mt_pending;    /*a second finger landed over a lone synthetic
	                      press, but the gesture is not classified yet:
	                      midpoint travel commits to a multi session,
	                      a quick lift of the pressing finger is typing
	                      rollover and must still tap*/
	int32_t mt_pending_cx, mt_pending_cy; /*contact midpoint when pending began*/
	int32_t mt_synth_id;  /*contact id owning the synthetic lone press*/
	int32_t mt_drag_x, mt_drag_y; /*position of the last synthetic DRAG (the
	                      DOWN position until the first one): travel is
	                      measured against what the client actually saw, so
	                      edges suppressed by the hold gate are carried into
	                      the first DRAG instead of being lost*/
	int32_t mt_last_x[X_TOUCH_MAX], mt_last_y[X_TOUCH_MAX];   /*last edge position per contact*/
	int32_t mt_press_x[X_TOUCH_MAX], mt_press_y[X_TOUCH_MAX]; /*position at its PRESS edge*/
	int mt_click_slack; /*extra UP->CLICK promotion distance for the
	                      synthetic touch UP in flight (finger jitter);
	                      reset per-event like mt_no_click*/
	gpos_t old_pos;
	gpos_t pos_delta;
	uint32_t drag_state;
	/*drag frame overlay: the scene pixels under the last-drawn outline,
	  so moving the outline restores the scene from the band instead of
	  repainting the whole display for every drag step*/
	graph_t* drag_band;
	grect_t drag_rect;      //where drag_band was taken from (clipped)
	int32_t drag_display;   //display the band belongs to
	bool drag_band_valid;   //the outline is on screen at drag_rect
} x_current_t;

typedef struct {
	uint32_t fps;
	uint32_t bg_proc_priority;

	graph_t* logo;
	char logo_fname[FS_FULL_NAME_MAX]; //x.json "logo": path kept for the setup X pane / restart
	char theme_name[THEME_NAME_MAX]; //x.json "theme": theme pack loaded at startup
	char xwm_fname[FS_FULL_NAME_MAX]; //x.json "xwm": window manager spawned at startup, empty for none
	char xwm_theme_name[THEME_NAME_MAX]; //name of the WM whose theme pack is loaded (its own name, not the x theme)
	x_theme_t theme;
	xwm_theme_t xwm_theme;

	bool multi_task;
	bool fps_async;   /*0: client repaint blocks until the server snapshots it (client fps capped to server fps).
	                    1: double-buffered, client repaint never blocks and keeps its own fps.*/
	bool hidpi;
	float hidpi_scale;
	bool hidpi_auto;   /*hidpi=-1 in x.json: derive from the actual display size*/
} x_conf_t;

typedef struct {
	uint32_t display_index;
	display_t display;
	graph_t* g;
	int32_t  g_shm_id;
	graph_t* g_display;
	grect_t desktop_rect;
	bool dirty;
	bool cursor_task;
	bool need_repaint;
	bool pending_flush; //flush is issued outside the server lock section
	/*a full rebuild was held because a window's decoration draw overran its
	  budget: the back buffer is missing that window's picture, so the input
	  handler's fast cursor redraw must not push any of it to the panel until
	  a complete rebuild lands (the frame path retries via cursor_task)*/
	bool rebuild_held;
	/*full rebuilds spent waiting for a window's painter to finish: a rebuild
	  paints the desktop over everything, so a mid-frame window cannot simply
	  be skipped the way an incremental repaint skips it*/
	uint32_t paint_wait;
	/*a frame owns the ctrl dirty list and the scan-out buffer from its
	  display_set_dirty() until its flush lands: the input handler's
	  fast cursor redraw must stay out for that whole window, or it
	  would overwrite the frame's dirty rects before the daemon reads
	  them*/
	bool flush_inflight;
	/*cursor dirty rects whose flush was skipped because the daemon was still
	  pushing (display_flush returned "skipped"): their composite sits in the
	  back buffer but never reached the framebuffer, so the next flush must
	  re-declare them or the old cursor image stays on the panel (ghost
	  cursor). Re-declared by the cursor fast path and by x_repaint; cleared
	  once a flush that covered them has actually landed.*/
	grect_t cursor_pending[6];
	uint8_t cursor_pending_num;
	uint32_t wait_ready; //frames spent waiting for the windows to get ready

	bool active;
} x_display_t;

typedef struct {
	gpos_t down_pos;
	gpos_t last_pos;
	uint32_t state; 
	bool busy;
} x_mouse_state_t;

typedef struct {
	xwin_t* win_xim;
	bool    win_xim_actived;
	int     down_win_fd;
	/*a physical keyboard (USB or BT) is attached: the on-screen XIM must
	  stay hidden while this holds. Refreshed by the paced /dev/keyb* probe
	  in xserver_step; read by xwin_call_xim to refuse a show request.*/
	bool    phys_kbd_connected;
	/*tic (ms) of the last /dev/keyb* connection probe, for XIM_KBD_POLL_MS*/
	uint64_t last_kbd_probe_ms;
	/*the focused window opened an input session (callXIM(true)) that was
	  never revoked. Unlike win_xim_actived this survives the physical-
	  keyboard hide, so the unplug edge knows whether an input session is
	  still open and the XIM may come back; cleared on callXIM(false),
	  unfocus and window close.*/
	bool    xim_wanted;
	/*tic (ms) of the last IME input event: touchpad events landing within
	  X_IM_TPAD_SUPPRESS_MS of it are dropped (palm rejection)*/
	uint64_t last_im_ms;
} x_im_state_t;

typedef struct {
	const char* display_man;
	x_display_t displays[DISP_MAX];
	uint32_t display_num;
	uint32_t current_display;

	int xwm_pid;
	uint32_t xwm_uuid;
	bool xwm_changed; //a new xwm registered: window geometry must be revalidated
	bool xwm_retained_decorations;

	/*vnc mirror (projects/vncd): /dev/vnc implements the libdisplay contract
	  with disp0's geometry. When present, every frame presented to the panel
	  is blitted into its pixel shm in parallel and flushed, so its RFB server
	  ships the same desktop to remote viewers. Probed/mirrored only in the
	  step main context OUTSIDE the server lock, like the panel flush.*/
	display_t vnc_display;
	graph_t* vnc_g;       /*vncd pixel shm canvas (mirror blit target)*/
	bool vnc_active;
	int vnc_pid;
	uint32_t vnc_uuid;
	uint64_t vnc_probe_ms; /*tic (ms) of the last /dev/vnc probe*/
	/*the input handler's cursor fast path presented a frame outside the
	  step flush loop: the next step must mirror it even with no
	  pending_flush (only a bool is written under the server lock; the
	  mirror IPC itself stays in the main context)*/
	bool vnc_mirror_req;
	/*setup asked for a different xwm (X_DCNTL_SET_CONF): the handler only
	  stages config.xwm_fname and raises this flag; xserver_step does the
	  kill + fork in the clean main context, never inside an IPC handler*/
	bool xwm_spawn_pending;

	/*circuit breaker state (see X_XWM_FAIL_LIMIT): consecutive DRAW_FRAME
	  failures, and the tic (ms) xwm was declared unresponsive (0 = it is
	  answering). While down, the render path keeps the last good decoration
	  rings and composites fresh content without live glass effects, the
	  structural getters fall back at once, and no step spends its budget
	  polling a peer that is not answering. */
	uint32_t xwm_fail_streak;
	uint64_t xwm_down_ms;

	bool show_cursor;
	cursor_t cursor;

	/*display sleep, driven by powerd's power-key short press ("sleep"/
	  "wake" dev commands): the scan-out is blanked once, compositing and
	  input delivery are paused and the step loop idles at X_SLEEP_STEP_MS.
	  sleep_blank requests the one-shot black flush on sleep entry; it is
	  consumed by xserver_step under the server lock. Wake marks every
	  display dirty so the first frame back is a full rebuild.*/
	bool sleeping;
	bool sleep_blank;
	/*tic (ms) of the last delivered input event (mouse/touch/key/IME),
	  stamped by handle_input; powerd's auto screen-off reads it through
	  the "idle" dev command to know when the desktop has been idle.*/
	uint64_t last_input_ms;
	/* absolute microsecond deadline of the next loop step; the step loop
	   paces itself to config.fps without integer-ms truncation drift */
	uint64_t next_step_us;

	xwin_t* win_head;
	xwin_t* win_tail;
	xwin_t* win_focus;
	xwin_t* win_launcher;
	xwin_t* win_last;

	x_mouse_state_t mouse_state;
	x_im_state_t im_state;
	x_current_t current;
	x_conf_t config;
	vdevice_t* dev;
} x_t;

/*the canvas the compositor reads a window's workspace from. There is no
  private snapshot any more: the buffer the client published into IS the
  snapshot, and it stays put until x_update_commit hands it back. In
  fps_async mode that is the handoff buffer the client copied its frame onto
  (front_index, published before the barrier), otherwise the client's own
  render target - which win_src_stable() only lets the compositor touch while
  the painter is parked or idle.*/
static inline graph_t* win_comp_src(xwin_t* win) {
	if(win->xinfo != NULL && win->xinfo->fps_async &&
			win->xinfo->front_index == 1)
		return win->ws_g2;
	return win->ws_g;
}

/*maximized and fullscreen windows fill the display edge to edge: xwm draws
  no frame, shadow or rounded corners for them, so no translucent frame
  pixels cut into their workspace*/
static inline bool win_edge_to_edge(xwin_t* win) {
	return win->xinfo->state == XWIN_STATE_MAX;
}

/*a window carrying both NO_FRAME and NO_TITLE has nothing for xwm to draw:
  no border ring, no shadow, no title bar and no buttons, so its winr is the
  workspace rect as is and the compositor keeps no frame_g-mediated path for
  it. NO_FRAME alone is NOT decoration-less: it only drops the border/shadow
  while the title band and buttons remain (see XWIN_STYLE_NO_FRAME).*/
static inline bool win_decoration_less(xwin_t* win) {
	return (win->xinfo->style & XWIN_STYLE_NO_FRAME) != 0 &&
			(win->xinfo->style & XWIN_STYLE_NO_TITLE) != 0;
}

/*whether an alpha window can be re-blended in place over its clean backdrop
  snapshot instead of forcing a whole-display rebuild. All of these must hold:
  - the window is translucent (alpha) and edge-to-edge (no decoration ring
    that would need xwm to redraw it);
  - a backdrop snapshot exists (allocated lazily by capture_backdrop);
  - the last full/placement blend landed at the current winr (shadow_valid +
    shadow_rect match), so the snapshot still describes exactly what is under
    the window right now.
  When true, win_dirty / mark_dirty_confirm skip the x_dirty escalation and
  draw_win's alpha branch restores the snapshot before blending the new
  content over it. Any structural change (move, resize, restack, wallpaper
  refresh, a lower window escalating for its own reasons) invalidates one of
  these and the full rebuild path runs as before.*/
static inline bool win_alpha_inplace_ok(xwin_t* win) {
	if(win->xinfo == NULL || !win->xinfo->alpha)
		return false;
	if(win->backdrop == NULL || !win->backdrop_valid)
		return false;
	return win->backdrop->w == win->xinfo->winr.w &&
			win->backdrop->h == win->xinfo->winr.h &&
			win->backdrop_rect.x == win->xinfo->winr.x &&
			win->backdrop_rect.y == win->xinfo->winr.y &&
			win->backdrop_rect.w == win->xinfo->winr.w &&
			win->backdrop_rect.h == win->xinfo->winr.h;
}

/*theme alpha here only means the frame has translucent edge/corner pixels;
  the workspace interior still gets copied opaquely and should not force the
  whole window into the expensive translucent-window path.

  Such frames are blended on top of the workspace (win_dirty forces
  frame_dirty for them), so their ws part has to live inside frame_g:
  xserverd copies it there and xwm draws the decorations over it.*/
static inline bool frame_cuts_ws(x_t* x, xwin_t* win) {
	if(win_decoration_less(win))
		return false;
	if(win_edge_to_edge(win))
		return false;
	return x->config.xwm_theme.frameAlpha;
}

/*the theme's background effect blends the desktop over the WHOLE
  window of an unfocused one (xwm's drawBGEffect runs over the entire
  winr). While that blend is live the workspace pixels only exist in
  frame_g, so content changes have to be copied there. Every other
  window without a translucent frame keeps pristine workspace pixels in
  the snapshot and gets composited straight from it.*/
static inline bool win_bg_effect_active(x_t* x, xwin_t* win) {
	return x->config.xwm_theme.bgEffect != 0 &&
			!win->xinfo->focused &&
			(win->xinfo->style & XWIN_STYLE_NO_BG_EFFECT) == 0 &&
			x->xwm_down_ms == 0; /*the blend lives in xwm's DRAW_FRAME: while
			  the breaker holds it down, composite the published buffer
			  directly instead of a stale blended ring*/
}

/*small rectangle helpers shared between the compositor modules*/
static inline bool rect_is_valid(const grect_t* r) {
	return r->w > 0 && r->h > 0;
}

static inline bool rect_contains(const grect_t* out, const grect_t* in) {
	return in->x >= out->x && in->y >= out->y &&
			(in->x + in->w) <= (out->x + out->w) &&
			(in->y + in->h) <= (out->y + out->h);
}

static inline void rect_union_to(grect_t* dst, const grect_t* src) {
	int32_t x0 = dst->x < src->x ? dst->x : src->x;
	int32_t y0 = dst->y < src->y ? dst->y : src->y;
	int32_t x1 = (dst->x + dst->w) > (src->x + src->w) ? (dst->x + dst->w) : (src->x + src->w);
	int32_t y1 = (dst->y + dst->h) > (src->y + src->h) ? (dst->y + dst->h) : (src->y + src->h);
	dst->x = x0;
	dst->y = y0;
	dst->w = x1 - x0;
	dst->h = y1 - y0;
}

static inline bool rect_overlap_or_touch(const grect_t* a, const grect_t* b) {
	if((a->x + a->w) < b->x || (b->x + b->w) < a->x)
		return false;
	if((a->y + a->h) < b->y || (b->y + b->h) < a->y)
		return false;
	return true;
}

static inline bool rect_clip_to_graph(graph_t* g, grect_t* r) {
	grect_t bounds = {0, 0, g->w, g->h};
	return grect_insect(&bounds, r);
}

/*core state helpers living in xserverd.c*/
bool check_xwm(x_t* x);
/*circuit breaker: xwm_usable is check_xwm plus the unresponsive gate (true
  again for one probe attempt per X_XWM_PROBE_MS while down). Every answered
  call reports xwm_draw_ok; every failed DRAW_FRAME reports xwm_draw_failed,
  which trips the breaker after X_XWM_FAIL_LIMIT consecutive failures. */
bool xwm_usable(x_t* x);
void xwm_draw_ok(x_t* x);
void xwm_draw_failed(x_t* x);
void x_release_canvases(x_t* x, ewokos_addr_t win, const int32_t* ids, int count);
void x_drain_frame_draw(x_t* x, xwin_t* win);
void x_free_canvas(x_t* x, graph_t* g);
void x_dirty(x_t* x, int32_t display_index);
void x_repaint_req(x_t* x, int32_t display_index);

/*server-wide state lock (xserver_dev.c): IPC_MULTI_TASK dispatches the
  handlers on concurrent kernel worker threads, so every access to x_t,
  the window list and the event pools must hold this mutex. Handlers may
  block in outbound IPC (xwm geometry, vfs_wakeup) while holding it; the
  blocking fb flush and the step pacing sleep deliberately run outside.*/
extern pthread_mutex_t x_server_lock;
void x_server_lock_enter(void);
void x_server_lock_leave(void);

/*vdevice entry points living in xserver_dev.c*/
int xserver_step(vdevice_t* dev, void* p);
int xserver_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
		int cmd, proto_t* in, proto_t* out, void* p);
int xserver_win_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p);
int xserver_win_close(vdevice_t* dev, int fd, int from_pid, ewokos_addr_t node, fsinfo_t* fsinfo, void* p);
int xserver_dev_cntl(vdevice_t* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p);

#endif
