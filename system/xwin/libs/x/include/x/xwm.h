#ifndef XWM_H
#define XWM_H

#include <graph/graph_ex.h>
#include <x/xcntl.h>
#include <x/xtheme.h>

#ifdef __cplusplus
extern "C" {
#endif

#define X_DEFAULT_XWM       "/sbin/x/xwm/xwm_opencde"

enum {
	XWM_CNTL_DRAW_FRAME = 0,
	XWM_CNTL_DRAW_DRAG_FRAME,
	XWM_CNTL_DRAW_DESKTOP,
	XWM_CNTL_GET_WIN_SPACE,
	XWM_CNTL_GET_MIN_SIZE,
	XWM_CNTL_GET_FRAME_AREAS,
	XWM_CNTL_SET_THEME,
	XWM_CNTL_RELEASE_CANVASES
};

/*Internal WM-only draw contract, appended after the legacy DRAW_FRAME fields.*/
typedef struct {
	uint32_t backdrop_generation;
	uint32_t clean_snapshot;
	uint32_t content_only;
	/*frame-coordinate band the content change is confined to (only ever
	  valid alongside content_only). The WM clips its client-area rebuild
	  to it; damage_valid 0 means the whole workspace.*/
	grect_t damage;
	uint32_t damage_valid;
	/*frame region currently held down by the pointer (XWM_PRESS_*), so the
	  WM can render the pressed half of the button/title feedback cycle*/
	uint32_t pressed;
} xwm_frame_meta_t;

/*pressed frame regions reported in xwm_frame_meta_t.pressed*/
enum {
	XWM_PRESS_NONE = 0,
	XWM_PRESS_TITLE,
	XWM_PRESS_CLOSE,
	XWM_PRESS_MIN,
	XWM_PRESS_MAX
};

typedef struct {
	xwm_frame_meta_t frame;
	int32_t backdrop_id;
	uint64_t serial;
} xwm_draw_context_t;

typedef struct {
	void* data;
	xwm_theme_t theme;
	/*current system theme name, seeded by XWM::loadTheme and refreshed
	  with every SET_THEME, so theme-file paths (icons/pattern) can be
	  resolved inside the IPC handler without a blocking GET_THEME call
	  back into xserverd (which waits on this handler - deadlock)*/
	char theme_name[THEME_NAME_MAX];

	void (*get_win_space)(int style, int state, grect_t* xr, grect_t* wsr, void* p);
	void (*get_close)(xinfo_t* info, grect_t* r, void* p);
	void (*get_min)(xinfo_t* info, grect_t* r, void* p);
	void (*get_min_size)(xinfo_t* info, int* w, int* h, void* p);
	void (*get_max)(xinfo_t* info, grect_t* r, void* p);
	void (*get_title)(xinfo_t* info, grect_t* r, void* p);
	void (*get_resize)(xinfo_t* info, grect_t* r, void* p);
	void (*get_frame)(xinfo_t* info, grect_t* r, void* p);

	void (*draw_desktop)(graph_t* g, void* p);
	void (*draw_title)(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_max)(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_min)(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_close)(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_resize)(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_frame)(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top, void* p);
	void (*draw_shadow)(graph_t* desktop_g, graph_t* frame_g, xinfo_t* info, bool top, void* p);
	void (*draw_bg_effect)(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, bool top, void* p);
	void (*draw_drag_frame)(graph_t* g, grect_t* r, void* p);
	void (*update_theme)(bool load_from_x, void* p);
	void (*release_window)(ewokos_addr_t win, void* p);
	bool retained_decorations;
	xwm_draw_context_t draw;
	/*XWM_PRESS_* region held down on the window being drawn right now;
	  refreshed from the DRAW_FRAME meta before the draw hooks run*/
	uint32_t pressed;
} xwm_t;

void xwm_run(xwm_t* xwm);

#ifdef __cplusplus
}
#endif

#endif
