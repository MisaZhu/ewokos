#include "x++/XWM.h"
#include <stdio.h>
#include <string.h>
#include <font/font.h>
#include <tinyjson/tinyjson.h>
#include <graph/graph_image.h>
#include <graph/graph_g2d.h>
#include <g2dclient/g2dclient.h>
#include <limits.h>
#include <x++/X.h>
#include <stdlib.h>
#include <unistd.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/klog.h>
#include <sys/shm.h>

using namespace Ewok;

static inline bool edgeToEdgeState(int state) {
	return state == XWIN_STATE_MAX;
}

static inline int effectiveFrameW(const xwm_theme_t& theme, int state) {
	return edgeToEdgeState(state) ? 0 : theme.frameW;
}

static inline int effectiveShadow(const xwm_theme_t& theme, int state) {
	return edgeToEdgeState(state) ? 0 : theme.shadow;
}

/*the border ring only sits in winr where getWinSpace reserved it: framed
  windows only, and never edge-to-edge (maximized) ones. A frameless window
  (XWIN_STYLE_NO_FRAME) carries no border, so its decoration rects start flush
  at the window edge instead of being inset by frameW*/
static inline int effectiveFrameWFor(const xwm_theme_t& theme, int style, int state) {
	if((style & XWIN_STYLE_NO_FRAME) != 0)
		return 0;
	return effectiveFrameW(theme, state);
}

/*the shadow bands only sit in winr where getWinSpace reserved them: framed
  windows only, and never edge-to-edge (maximized) ones. A frameless window
  (XWIN_STYLE_NO_FRAME) carries no shadow - nothing may be subtracted from its
  extents nor stamped onto its right/bottom edges*/
static inline int effectiveShadowFor(const xwm_theme_t& theme, int style, int state) {
	if((style & XWIN_STYLE_NO_FRAME) != 0)
		return 0;
	return effectiveShadow(theme, state);
}

/*-------get area functions.----------*/
void XWM::getWinSpace(int style, int state, grect_t* xr, grect_t* winr) {
	winr->x = xr->x;
	winr->y = xr->y;
	winr->w = xr->w;
	winr->h = xr->h;

	/*fullscreen windows fill the display edge to edge, so they get no title
	  either; maximized ones keep theirs. A frameless window (NO_FRAME) keeps
	  its title band too - only the border ring and shadow are dropped below*/
	if((style & XWIN_STYLE_NO_TITLE) == 0) {
		winr->y = xr->y - xwm.theme.titleH;
		winr->h = xr->h + xwm.theme.titleH;
	}

	/*maximized and fullscreen windows fill the display edge to edge, so the
	  frame and shadow have no room there and must not be counted into the
	  outer size: otherwise the window overshoots the display and its
	  right/bottom part gets cut away*/
	int frameW = effectiveFrameW(xwm.theme, state);
	int shadow = effectiveShadow(xwm.theme, state);

	if((style & XWIN_STYLE_NO_FRAME) == 0) {
		winr->x -= frameW;
		winr->w += 2*frameW + shadow;
		winr->y -= frameW;
		winr->h += 2*frameW + shadow;
	}
}

static void get_win_space(int style, int state, grect_t* xr, grect_t* winr, void* p) {
	((XWM*)p)->__getWinSpace(style, state, xr, winr);
}

void XWM::getTitle(xinfo_t* info, grect_t* rect) {
	int frameW = effectiveFrameWFor(xwm.theme, info->style, info->state);
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	rect->x = frameW;
	rect->y = frameW;
	rect->w = info->winr.w - frameW*2 - shadow;
	rect->h = xwm.theme.titleH;
}

static void get_title(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getTitle(info, rect);
}

void XWM::getMin(xinfo_t* info, grect_t* rect) {
	int frameW = effectiveFrameWFor(xwm.theme, info->style, info->state);
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	rect->x = info->winr.w - xwm.theme.titleH*2 - frameW - shadow;
	rect->y = frameW;
	rect->w = xwm.theme.titleH;
	rect->h = xwm.theme.titleH;
}

static void get_min(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getMin(info, rect);
}

void XWM::getMax(xinfo_t* info, grect_t* rect) {
	int frameW = effectiveFrameWFor(xwm.theme, info->style, info->state);
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	rect->x = info->winr.w - xwm.theme.titleH - frameW - shadow;
	rect->y = frameW;
	rect->w = xwm.theme.titleH;
	rect->h = xwm.theme.titleH;
}

static void get_max(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getMax(info, rect);
}

void XWM::getClose(xinfo_t* info, grect_t* rect) {
	int frameW = effectiveFrameWFor(xwm.theme, info->style, info->state);
	rect->x = frameW;
	rect->y = frameW;// - titleH;
	rect->w = xwm.theme.titleH;
	rect->h = xwm.theme.titleH;
}

void XWM::getFrame(xinfo_t* info, grect_t* rect) {
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	rect->x = 0;
	rect->y = 0;// - titleH;
	rect->w = info->winr.w - shadow;
	rect->h = info->winr.h - shadow;
}

static void get_close(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getClose(info, rect);
}

static void get_frame(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getFrame(info, rect);
}

void XWM::getResize(xinfo_t* info, grect_t* rect) {
	int rszW = X::hidpiSize(20);
	int frameW = effectiveFrameWFor(xwm.theme, info->style, info->state);
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	rect->x = info->winr.w - rszW - frameW - shadow;
	rect->y = info->winr.h - rszW - frameW - shadow;
	rect->w = rszW + frameW;
	rect->h = rszW + frameW;
}

static void get_resize(xinfo_t* info, grect_t* rect, void* p) {
	((XWM*)p)->__getResize(info, rect);
}

void XWM::getMinSize(xinfo_t* info, int* w, int* h) {
	(void)info;
	*w = xwm.theme.titleH*5;
	*h = xwm.theme.titleH*2;
}

static void get_min_size(xinfo_t* info, int* w, int* h, void* p) {
	((XWM*)p)->__getMinSize(info, w, h);
}

/*-------draw functions.----------*/

void XWM::drawDragFrame(graph_t* g, grect_t* r) {
	int x = r->x;
	int y = r->y;
	int w = r->w - xwm.theme.shadow;
	int h = r->h - xwm.theme.shadow;

	int wd = xwm.theme.frameW;
	if(wd <= 0)
		wd = 2;
	graph_frame(g, r->x-wd, r->y-wd, 
			r->w+wd*2, r->h+wd*2, wd, 0x88ffffff, false);
}

static void draw_drag_frame(graph_t* g, grect_t* r, void* p) {
	((XWM*)p)->__drawDragFrame(g, r);
}

void XWM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	uint32_t fg, bg;
	getColor(&fg, &bg, top);

	if((info->style & XWIN_STYLE_NO_TITLE) == 0) {
		graph_rect(frame_g, r->x, r->y, r->w, xwm.theme.titleH+xwm.theme.frameW, fg);
	}

	//win box
	for(uint32_t i=0; i<xwm.theme.frameW; i++) {
		graph_rect(frame_g, r->x+i, r->y+i, r->w-i*2, r->h-i*2, fg);
	}
}

static void draw_frame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawFrame(desktop_g, frame_g, ws_g, info, r, top);
}

void XWM::drawShadow(graph_t* desktop_g, graph_t* g, xinfo_t* info, bool top) {
	/*a maximized window fills the display edge to edge: getWinSpace reserved
	  no shadow band in its winr, so there is nowhere to put the shadow -
	  drawing it would stamp the bands over the window's own right/bottom
	  edge pixels (the title bar included)*/
	int shadow = effectiveShadowFor(xwm.theme, info->style, info->state);
	if(shadow == 0)
		return;
	/*the shadow lives in the right/bottom bands getWinSpace reserved in
	  winr; the silhouette follows the theme's corner radius*/
	uint32_t color = 0x88000000;
	graph_shadow_round(g, 0, 0, info->winr.w, info->winr.h,
			(int)xwm.theme.round, shadow, color);
}

void draw_shadow(graph_t* desktop_g, graph_t* g, xinfo_t* info, bool top, void* p) {
	((XWM*)p)->__drawShadow(desktop_g, g, info, top);
}

static void release_window(ewokos_addr_t win, void* p) {
	((XWM*)p)->__releaseWindow(win);
}

void update_theme(bool loadFromX, void* p) {
	((XWM*)p)->__updateTheme(loadFromX);
}

static void draw_bg_effect(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, bool top, void* p) {
	((XWM*)p)->__drawBGEffect(desktop_g, frame_g, ws_g, info, top);
}

/*Pressed-half of the button/title feedback: while the pointer holds the
  region down, swap to the sunken face of the theme colour so it reads as
  pushed in; the release redraws with the normal raised face again.*/
static void press_feedback(xwm_t* xwm, uint32_t press, uint32_t* fg, uint32_t* bg) {
	if(xwm->pressed != press)
		return;
	uint32_t dark, bright;
	graph_get_3d_color(*bg, &dark, &bright);
	*bg = dark;
	*fg = bright;
}

void XWM::drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	press_feedback(&xwm, XWM_PRESS_TITLE, &fg, &bg);
	graph_fill_rect(g, r->x, r->y, r->w, xwm.theme.titleH, bg);//title box
	graph_rect(g, r->x, r->y, r->w, xwm.theme.titleH, fg);//title box
}

static void draw_title(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawTitle(desktop_g, g, info, r, top);
}

void XWM::drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	press_feedback(&xwm, XWM_PRESS_MIN, &fg, &bg);

	graph_fill_rect(g, r->x, r->y, r->w, r->h, bg);
	graph_rect(g, r->x+4, r->y+r->h-8, r->w-8, 4, fg);
}

static void draw_min(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawMin(g, info, r, top);
}

void XWM::drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	press_feedback(&xwm, XWM_PRESS_MAX, &fg, &bg);

	graph_fill_rect(g, r->x, r->y, r->w, r->h, bg);
	graph_rect(g, r->x+4, r->y+4, r->w-12, r->h-12, fg);
	graph_rect(g, r->x+4, r->y+4, r->w-8, r->h-8, fg);
}

static void draw_max(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawMax(g, info, r, top);
}

void XWM::drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	press_feedback(&xwm, XWM_PRESS_CLOSE, &fg, &bg);

	graph_fill_rect(g, r->x, r->y, r->w, r->h, bg);
	graph_rect(g, r->x+4, r->y+4, r->w-8, r->h-8, fg);
}

static void draw_close(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawClose(g, info, r, top);
}

void XWM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(!top)
		return;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);

	graph_fill_rect(g, r->x, r->y, r->w, r->h, bg);
	graph_rect(g, r->x+3, r->y+3, r->w-6, r->h-6, fg);
	graph_rect(g, r->x, r->y, r->w, r->h, fg);
}

static void draw_resize(graph_t* g, xinfo_t* info, grect_t* r, bool top, void* p) {
	((XWM*)p)->__drawResize(g, info, r, top);
}

graph_t* XWM::genDesktopPattern(void) {
	graph_t* g = graph_new(NULL, 64, 64);
	if(g != NULL && g->buffer != NULL)
		graph_draw_dot_pattern(g, 0, 0, g->w, g->h, xwm.theme.desktopBGColor, xwm.theme.desktopFGColor, 2, 1);
	return g;
}

uint32_t XWM::getPatternMode(graph_t* g, float* scale) {
	if(xwm.theme.desktopPatternMode != DESKTOP_PATTERN_AUTO)
		return xwm.theme.desktopPatternMode;
	
	float scaleX = (float)g->w / desktopPattern->w;
	float scaleY = (float)g->h / desktopPattern->h;
	*scale = (scaleX > scaleY) ? scaleX : scaleY;

	uint32_t patternMode = DESKTOP_PATTERN_TILE;
	if(scaleX > 1.6 || scaleY > 1.6)
		patternMode = DESKTOP_PATTERN_TILE;
	else if(scaleX < 1.0 && scaleY < 1.0)
		patternMode = DESKTOP_PATTERN_CENTER;
	else {
		float sc = scaleX / scaleY;
		if(sc > 0.8 && sc < 1.2)
			patternMode = DESKTOP_PATTERN_FIT;
	}
	return patternMode;
}

void XWM::drawDesktop(graph_t* g) {
	uint32_t patternMode = xwm.theme.desktopPatternMode;
	if(desktopPattern == NULL) {
		desktopPattern = genDesktopPattern();
	}
	else {
		float scale = 1.0;
		patternMode = getPatternMode(g, &scale);
		if(scale != 1.0 && !patternFit && patternMode == DESKTOP_PATTERN_FIT) {
			// Calculate scale to fit desktop while maintaining aspect ratio
			// Use the smaller dimension to ensure the pattern fills the entire screen
			//graph_t * desktopPatternFit = graph_scale_fitf(desktopPattern, g->w, g->h);
			graph_t * desktopPatternFit = graph_new_shm(g->w, g->h);
			if(desktopPatternFit != NULL) {
				graph_scale_fit_tof(desktopPattern, desktopPatternFit);
				graph_free(desktopPattern);
				desktopPattern = desktopPatternFit; 
			}
			patternFit = true;
		}
	}

	if(desktopPattern == NULL || desktopPattern->buffer == NULL ||
			desktopPattern->w <= 0 || desktopPattern->h <= 0) {
		graph_clear(g, xwm.theme.desktopBGColor);
		return;
	}

	// Calculate center of screen
	int centerX = g->w / 2;
	int centerY = g->h / 2;
	
	// Calculate starting position to center the pattern
	// Align so that a pattern is centered at the screen center
	int startX = centerX - (desktopPattern->w / 2);
	int startY = centerY - (desktopPattern->h / 2);
	
	if(patternMode == DESKTOP_PATTERN_TILE) {
		// Adjust to ensure we cover the entire screen by going backwards first
		while(startX > 0) startX -= desktopPattern->w;
		while(startY > 0) startY -= desktopPattern->h;
		
		// Tile from the adjusted start position to cover entire screen
		for(int y = startY; y < g->h; y += desktopPattern->h) {
			for(int x = startX; x < g->w; x += desktopPattern->w) {
				graph_blt(desktopPattern, 0, 0, desktopPattern->w, desktopPattern->h,
						g, x, y, desktopPattern->w, desktopPattern->h);
			}
		}
	}
	else if(patternMode == DESKTOP_PATTERN_CENTER ||
			patternMode == DESKTOP_PATTERN_FIT) {
		grect_t covered = {startX, startY, desktopPattern->w, desktopPattern->h};
		grect_t bounds = {0, 0, g->w, g->h};
		if(grect_insect(&bounds, &covered)) {
			uint32_t bg = xwm.theme.desktopBGColor;
			graph_set(g, 0, 0, g->w, covered.y, bg);
			graph_set(g, 0, covered.y + covered.h, g->w, g->h-covered.y-covered.h, bg);
			graph_set(g, 0, covered.y, covered.x, covered.h, bg);
			graph_set(g, covered.x + covered.w, covered.y, g->w-covered.x-covered.w, covered.h, bg);
		}
		else
			graph_clear(g, xwm.theme.desktopBGColor);
		graph_blt(desktopPattern, 0, 0, desktopPattern->w, desktopPattern->h,
				g, startX, startY, desktopPattern->w, desktopPattern->h);
	}
	else
		graph_clear(g, xwm.theme.desktopBGColor);
}

static void draw_desktop(graph_t* g, void* p) {
	((XWM*)p)->__drawDesktop(g);
}

/* Adreno's native pitch is a multiple of 64 bytes. Keep the aligned
   storage separate from the requested rectangle to avoid exposing the
   padding or including it in the blur. Other engines retain their layout. */
int XWM::frostPitch(int width) {
	static int align = -1;
	if(align < 0) {
		uint32_t version = 0;
		align = g2d_get_version(&version) == 0 && version == 690;
	}
	return align && width > 0 && width <= INT_MAX-15 ? (width+15)&~15 : width;
}

graph_t* XWM::frostCanvas(int pitch, int height) {
	if(pitch <= 0 || height <= 0 || pitch > INT_MAX/4/height)
		return NULL;
	graph_t* g = graph_new_shm(pitch, height);
	if(g == NULL)
		g = graph_new(NULL, pitch, height);
	if(g && !g->buffer) {
		graph_free(g);
		return NULL;
	}
	return g;
}

void XWM::blurFrost(graph_t* g, int width, int radius) {
	if(radius <= 0 || width <= 0 || width > g->w)
		return;
	/* libgraph's counters are process-local. Sample only this call, not
	   shadow masks or any blur dispatched by xserverd. The WM's draw
	   callbacks are serialized. Log first use, then powers of two. */
	static uint32_t device, local;
	uint32_t before, after, unsupported, canvas, rect, tmp, driver;
	graph_g2d_blur_stats(&before, NULL, NULL, NULL, NULL, NULL);
	graph_gaussian_blur(g, 0, 0, width, g->h, radius);
	graph_g2d_blur_stats(&after, &unsupported, &canvas, &rect, &tmp, &driver);
	uint32_t count = after != before ? ++device : ++local;
	if((count & (count-1)) == 0)
		slog("xwm frost device=%u local=%u size=%dx%d pitch=%d shm=%d "
		     "wm-all-blur declines unsupported=%u canvas=%u rect=%u tmp=%u driver=%u\n",
		     device, local, width, g->h, g->w, g->shm_id > 0,
		     unsupported, canvas, rect, tmp, driver);
}

void XWM::drawBGEffect(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, bool top) {
	if(top || xwm.theme.bgEffect == BG_EFFECT_NONE)
		return;

	/*desktop_g is either the whole display (the window sits at winr.x/winr.y
	  inside it) or, when frame_blur is on, a clean window-local backdrop
	  snapshot xserverd handed us whose (0,0) already maps to the window
	  top-left. Pick the source origin accordingly: using winr.x/winr.y on
	  the window-local backdrop sampled far outside it and left the effect
	  misaligned with the window.*/
	int sx = info->winr.x;
	int sy = info->winr.y;
	if(desktop_g->w == (int)info->winr.w && desktop_g->h == (int)info->winr.h) {
		sx = 0;
		sy = 0;
	}

	int w = (int)info->winr.w;
	int h = (int)info->winr.h;

	/*work on a private copy of the backdrop, never on desktop_g itself: the
	  frame_blur snapshot is reused across frames, so blurring it in place
	  would feed the previous blur back and smear a bit more every frame.*/
	graph_t* bg = frostCanvas(xwm.theme.bgEffect == BG_EFFECT_GAUSSIAN ? frostPitch(w) : w, h);
	if(bg == NULL)
		return;
	graph_blt(desktop_g, sx, sy, w, h, bg, 0, 0, w, h);

	/*blend the decorations/content already in frame_g over the backdrop copy,
	  then run the effect over the blended picture*/
	graph_blt_alpha(frame_g, 0, 0, w, h, bg, 0, 0, w, h, 0x88);

	switch(xwm.theme.bgEffect) {
		case BG_EFFECT_DOT:
			graph_draw_dot_pattern(bg, 0, 0, w, h, 0x33ffffff, 0x33000000, 2, 1);
			break;
		case BG_EFFECT_GAUSSIAN:
			blurFrost(bg, w, 3);
			break;
		case BG_EFFECT_TRANSPARENT:
		default:
			break;
	}

	graph_blt(bg, 0, 0, w, h, frame_g, 0, 0, w, h);
	graph_free(bg);
}

void XWM::getColor(uint32_t *fg, uint32_t* bg, bool top) {
	if(top) {
		*fg = xwm.theme.frameFGColor;
		*bg = xwm.theme.frameBGColor;
	}
	else {
		*fg = color_gray(xwm.theme.frameFGColor);
		*bg = color_gray(xwm.theme.frameBGColor);
		//*fg = graph_get_dark_color(xwm.theme.frameFGColor);
		//*bg = graph_get_dark_color(xwm.theme.frameBGColor);
	}
}

void XWM::updateTheme(bool loadFromX) {
	if(loadFromX) {
		int xserv_pid = dev_get_pid("/dev/x");
		if(xserv_pid < 0)
			return;

		proto_t out;
		PF->init(&out);
		if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_XWM_THEME, NULL, &out) != 0) {
			PF->clear(&out);
			return;
		}	
		proto_read_to(&out, &xwm.theme, sizeof(xwm_theme_t));
		PF->clear(&out);
	}

	/*the title text size follows the title band instead of a fixed
	  font_size config: every WM draws and measures its title with
	  theme.fontSize, so 2/3 of the band height keeps the same proportion
	  at any Title height setting. titleH is already HiDPI-scaled by the
	  theme loader, so the text scales with the density too.*/
	xwm.theme.fontSize = xwm.theme.titleH * 2 / 3;

	if(font != NULL) {
		font_free(font);
		font = NULL;
	}
 	font = font_new(xwm.theme.fontName, true);

	patternFit = false;
	if(desktopPattern != NULL) {
		graph_free(desktopPattern);
		desktopPattern = NULL;
	}
	if(xwm.theme.patternName[0] != 0 && strcmp(xwm.theme.patternName, "none") != 0) {
		char fname[FS_FULL_NAME_MAX+1] = {0};
		/*resolve from the cached theme name: x_get_theme_fname would call
		  GET_THEME back into xserverd, deadlocking when this runs inside
		  the SET_THEME handler (the server waits on that handler).
		  An absolute patternName (setup's file dialog) is used as-is,
		  exactly like x_get_theme_fname does.*/
		if(xwm.theme.patternName[0] == '/')
			strncpy(fname, xwm.theme.patternName, FS_FULL_NAME_MAX);
		else if(xwm.theme_name[0] != 0)
			snprintf(fname, FS_FULL_NAME_MAX, "%s/%s/%s",
					X_XWM_THEME_ROOT, xwm.theme_name, xwm.theme.patternName);
		else
			snprintf(fname, FS_FULL_NAME_MAX, "%s/%s",
					X_XWM_THEME_ROOT, xwm.theme.patternName);
		graph_t* img = graph_image_new_bg(fname, xwm.theme.desktopBGColor);
		if(img == NULL || img->buffer == NULL) {
			if(img != NULL) graph_free(img);
			return;
		}
		desktopPattern = graph_new_shm(img->w, img->h);
		if(desktopPattern != NULL) {
			memcpy(desktopPattern->buffer, img->buffer, img->w * img->h * 4);
			graph_free(img);
		}
		else {
			desktopPattern = img;
		}
	}
}

/*-------per-user theme config.----------
  The setup app saves appearance settings under $HOME/.setup (x/theme.json
  for the system theme, xwm/theme.json for the WM theme, same schema as the
  system theme files). xwm runs as the logged-in user, so it can read the
  user's home even when xserverd (sys/root) cannot - that is why the
  user-directory-first lookup lives here: right after the system theme is
  loaded, any saved user config is overlaid onto BOTH the server's x theme
  and its xwm theme, so the settings survive into every new session.*/

static void setup_conf_fname(const char* sub, char* fname, uint32_t len) {
	const char* home = getenv("HOME");
	char homeBuf[FS_FULL_NAME_MAX];
	if(home == NULL || home[0] == 0) {
		const char* user = getenv("USER");
		if(user == NULL || user[0] == 0)
			user = "root";
		snprintf(homeBuf, sizeof(homeBuf), "/home/%s", user);
		home = homeBuf;
	}
	snprintf(fname, len, "%s/.setup/%s", home, sub);
}

/*only fields the user file actually declares are overridden; anything
  missing keeps the system theme's value*/
static void conf_overlay_int(json_var_t* conf, const char* key, uint32_t* field, bool hidpi) {
	if(json_var_find_var(conf, key) == NULL)
		return;
	int v = json_get_int(conf, key);
	*field = hidpi ? (uint32_t)x_hidpi_size(v) : (uint32_t)v;
}

static void conf_overlay_str(json_var_t* conf, const char* key, char* field, uint32_t len) {
	if(json_var_find_var(conf, key) == NULL)
		return;
	const char* v = json_get_str(conf, key);
	memset(field, 0, len);
	strncpy(field, v, len-1);
}

static void load_user_x_theme(int xserv_pid, x_theme_t* theme) {
	char fname[FS_FULL_NAME_MAX];
	setup_conf_fname("x/theme.json", fname, FS_FULL_NAME_MAX);
	json_var_t* conf = json_parse_file(fname);
	if(conf == NULL)
		return;

	conf_overlay_str(conf, "font", theme->fontName, FONT_NAME_MAX);
	conf_overlay_int(conf, "font_size", &theme->fontSize, true);
	conf_overlay_int(conf, "fg_color", &theme->fgColor, false);
	conf_overlay_int(conf, "bg_color", &theme->bgColor, false);
	conf_overlay_int(conf, "doc_fg_color", &theme->docFGColor, false);
	conf_overlay_int(conf, "doc_bg_color", &theme->docBGColor, false);
	conf_overlay_int(conf, "fg_disable_color", &theme->fgDisableColor, false);
	conf_overlay_int(conf, "bg_disable_color", &theme->bgDisableColor, false);
	conf_overlay_int(conf, "select_color", &theme->selectColor, false);
	conf_overlay_int(conf, "select_bg_color", &theme->selectBGColor, false);
	conf_overlay_int(conf, "title_color", &theme->titleColor, false);
	conf_overlay_int(conf, "title_bg_color", &theme->titleBGColor, false);
	if(json_var_find_var(conf, "no_window_bg") != NULL)
		theme->noWindowBG = json_get_int(conf, "no_window_bg") != 0;
	json_var_unref(conf);

	theme->uuid++;
	proto_t in;
	PF->init(&in)->add(&in, theme, sizeof(x_theme_t));
	dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_THEME, &in, NULL);
	PF->clear(&in);
}

static void load_user_xwm_theme(int xserv_pid) {
	char fname[FS_FULL_NAME_MAX];
	setup_conf_fname("xwm/theme.json", fname, FS_FULL_NAME_MAX);
	json_var_t* conf = json_parse_file(fname);
	if(conf == NULL)
		return;

	xwm_theme_t theme;
	proto_t out;
	PF->init(&out);
	if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_XWM_THEME, NULL, &out) != 0) {
		PF->clear(&out);
		json_var_unref(conf);
		return;
	}
	proto_read_to(&out, &theme, sizeof(xwm_theme_t));
	PF->clear(&out);

	conf_overlay_str(conf, "font", theme.fontName, FONT_NAME_MAX);
	conf_overlay_str(conf, "pattern", theme.patternName, THEME_NAME_MAX);
	conf_overlay_int(conf, "pattern_mode", &theme.desktopPatternMode, false);
	conf_overlay_int(conf, "frame_fg_color", &theme.frameFGColor, false);
	conf_overlay_int(conf, "frame_bg_color", &theme.frameBGColor, false);
	conf_overlay_int(conf, "desktop_fg_color", &theme.desktopFGColor, false);
	conf_overlay_int(conf, "desktop_bg_color", &theme.desktopBGColor, false);
	conf_overlay_int(conf, "frame_width", &theme.frameW, true);
	conf_overlay_int(conf, "shadow", &theme.shadow, true);
	conf_overlay_int(conf, "round", &theme.round, true);
	conf_overlay_int(conf, "title_h", &theme.titleH, true);
	conf_overlay_int(conf, "bg_effect", &theme.bgEffect, false);
	if(json_var_find_var(conf, "frame_alpha") != NULL)
		theme.frameAlpha = json_get_int(conf, "frame_alpha") != 0;
	else if(json_var_find_var(conf, "alpha") != NULL)
		theme.frameAlpha = json_get_int(conf, "alpha") != 0;
	conf_overlay_int(conf, "frame_blur", &theme.frameBlur, false);
	conf_overlay_int(conf, "ws_blur", &theme.wsBlur, false);
	json_var_unref(conf);

	proto_t in;
	PF->init(&in)->add(&in, &theme, sizeof(xwm_theme_t));
	dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_XWM_THEME, &in, NULL);
	PF->clear(&in);
}

void XWM::loadTheme(const char* own_name) {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0) {
		return;
	}

	/*x_get_theme refreshes the local hidpi cache; the x server theme itself
	  is independent of the WM theme, which follows the WM's own name.*/
	x_theme_t cur;
	if(x_get_theme(&cur) != 0) {
		return;
	}

	/*the WM theme is keyed by the WM's own name (executable basename), not
	  the x "theme" key: it seeds theme_name for handler-context file lookups
	  (pattern) and the SET_XWM registration. A GET_THEME callback from inside
	  the SET_THEME handler would deadlock against xserverd, which waits on
	  that handler's reply; SET_THEME keeps the name fresh afterwards.*/
	memset(xwm.theme_name, 0, THEME_NAME_MAX);
	if(own_name != NULL && own_name[0] != 0) {
		const char* base = strrchr(own_name, '/');
		strncpy(xwm.theme_name, base != NULL ? base+1 : own_name, THEME_NAME_MAX-1);
	}
	else
		strncpy(xwm.theme_name, cur.name, THEME_NAME_MAX-1);

	/*the server loads the WM theme at boot and keeps it as live state;
	  run()'s updateTheme(true) adopts it. Triggering LOAD_XWM_THEME here
	  would re-read theme.json and wipe live tweaks (setup's wallpaper
	  pick, sliders) on every WM switch/restart.*/

	/*user config wins over the system theme for the x server theme and the
	  WM theme alike, overlay scales sizes exactly the way the server does.*/
	load_user_x_theme(xserv_pid, &cur);
	load_user_xwm_theme(xserv_pid);

	onLoadTheme();
}

XWM::XWM(void) {
	font_init();
	memset(&xwm, 0, sizeof(xwm_t));

	desktopPattern = NULL;
	patternFit = false;

	xwm.theme.desktopBGColor = 0xff555588;
	xwm.theme.desktopFGColor = 0xff8888aa;
	xwm.theme.frameBGColor = 0xffaaaaaa;
	xwm.theme.frameFGColor = 0xff222222;
	xwm.theme.frameW = 2;
	xwm.theme.titleH = 24;
	font = NULL;

	xwm.data = this;
	xwm.get_win_space = get_win_space;
	xwm.get_close = get_close;
	xwm.get_max = get_max;
	xwm.get_min = get_min;
	xwm.get_title = get_title;
	xwm.get_resize = get_resize;
	xwm.get_min_size = get_min_size;
	xwm.get_frame = get_frame;

	xwm.draw_bg_effect = draw_bg_effect;
	xwm.draw_frame = draw_frame;
	xwm.draw_drag_frame = draw_drag_frame;
	xwm.draw_close = draw_close;
	xwm.draw_title = draw_title;
	xwm.draw_min = draw_min;
	xwm.draw_max = draw_max;
	xwm.draw_resize = draw_resize;
	xwm.draw_desktop = draw_desktop;
	xwm.draw_shadow = draw_shadow;
	xwm.update_theme = update_theme;
	xwm.release_window = release_window;
}

XWM::~XWM(void) {
	if(desktopPattern != NULL)
		graph_free(desktopPattern);
	if(font != NULL)
		font_free(font);
	font_quit();
}

void XWM::run(void) {
	updateTheme(true);
	xwm_run(&xwm);
}
