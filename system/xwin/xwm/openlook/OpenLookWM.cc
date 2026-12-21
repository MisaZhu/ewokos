#include "OpenLookWM.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vfs.h>
#include <ewoksys/klog.h>
#include <graph/graph_image.h>
#include <x++/X.h>
#include <x/x.h>
#include <stdlib.h>
#include <string.h>

using namespace Ewok;

static inline int hs(int v) { return X::hidpiSize(v); }

/*Theme icons are 1x pixel art (corner brackets, button glyphs): upscale by
  the effective device-pixel ratio with nearest neighbour so they stay crisp
  and keep their proportion against the HiDPI-scaled title bar and frame.
  Pixels are copied verbatim, so per-pixel alpha survives. Takes ownership
  of the source graph.*/
static graph_t* hidpiIcon(graph_t* icon) {
	float ratio = x_hidpi_ratio();
	if(icon == NULL || icon->buffer == NULL || ratio <= 1.0f)
		return icon;
	int w = (int)(icon->w * ratio + 0.5f);
	int h = (int)(icon->h * ratio + 0.5f);
	graph_t* ret = graph_new(NULL, w, h);
	if(ret == NULL || ret->buffer == NULL) {
		if(ret != NULL)
			graph_free(ret);
		return icon;
	}
	for(int y = 0; y < h; y++) {
		const uint32_t* src = icon->buffer + (uint32_t)(y * icon->h / h) * icon->w;
		uint32_t* dst = ret->buffer + (uint32_t)y * w;
		for(int x = 0; x < w; x++)
			dst[x] = src[x * icon->w / w];
	}
	graph_free(icon);
	return ret;
}

static graph_t* loadThemeIcon(const char* themeName, const char* name) {
	char fname[FS_FULL_NAME_MAX+1] = {0};
	/*resolve from the theme name carried by xwm: x_get_theme_fname would
	  call GET_THEME back into xserverd, and onLoadTheme also runs inside
	  the SET_THEME handler while the server waits on this process - that
	  callback deadlocks both (setup Apply froze here)*/
	if(themeName != NULL && themeName[0] != 0)
		snprintf(fname, FS_FULL_NAME_MAX, "%s/%s/xwm/%s",
				X_THEME_ROOT, themeName, name);
	else
		x_get_theme_fname(X_THEME_ROOT, "xwm", name, fname, FS_FULL_NAME_MAX);
	return hidpiIcon(graph_image_new(fname));
}

/*All xwm theme metrics (titleH/frameW/shadow/round) arrive already
  HiDPI-scaled from the theme loader, so getWinSpace reserves exactly the
  border and shadow band drawFrame/drawShadow paint. Reload the icons too,
  so a runtime theme or hidpi switch rescales them with the metrics.*/
void OpenLookWM::updateTheme(bool loadFromX) {
	XWM::updateTheme(loadFromX);
	onLoadTheme();
}

void OpenLookWM::drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
}

void OpenLookWM::drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(frameMaxIcon == NULL)
		return;

	if(xwm.pressed == XWM_PRESS_MAX) {
		uint32_t fg, bg;
		getColor(&fg, &bg, top);
		uint32_t dark, bright;
		graph_get_3d_color(bg, &dark, &bright);
		graph_fill_rect(g, r->x, r->y, r->w, r->h, dark);
	}
	graph_blt_alpha(frameMaxIcon, 0, 0, frameMaxIcon->w, frameMaxIcon->h,
			g, r->x + (r->w-frameMaxIcon->w)/2,
			r->y + (r->h-frameMaxIcon->h)/2, frameMaxIcon->w, frameMaxIcon->h, 0xff);
}

void OpenLookWM::drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(frameCloseIcon == NULL)
		return;
	if(xwm.pressed == XWM_PRESS_CLOSE) {
		uint32_t fg, bg;
		getColor(&fg, &bg, top);
		uint32_t dark, bright;
		graph_get_3d_color(bg, &dark, &bright);
		graph_fill_rect(g, r->x, r->y, r->w, r->h, dark);
	}
	graph_blt_alpha(frameCloseIcon, 0, 0, frameCloseIcon->w, frameCloseIcon->h,
			g, r->x + (r->w-frameCloseIcon->w)/2,
			r->y + (r->h-frameCloseIcon->h)/2, frameCloseIcon->w, frameCloseIcon->h, 0xff);
}

/*Drag with a thin rubber-band outline, not the full border. xserverd
  restores the band around the drag rect using the theme's RAW frame_width
  (openlook: 4), so keep the outline no thicker than that or the outer ring
  trails on the desktop.*/
void OpenLookWM::drawDragFrame(graph_t* g, grect_t* r) {
	int wd = hs(2);
	graph_frame(g, r->x-wd, r->y-wd, 
			r->w+wd*2, r->h+wd*2, wd, 0x88ffffff, false);
}

void OpenLookWM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
}

void OpenLookWM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	uint32_t fg, bg;
	getColor(&fg, &bg, top);

	int x = r->x;
	int y = r->y;
	int w = r->w;
	int h = r->h;

	graph_fill_rect(frame_g, x, y, w, xwm.theme.frameW, bg);
	graph_fill_rect(frame_g, x, y, xwm.theme.frameW, h, bg);
	graph_fill_rect(frame_g, x, y+h-xwm.theme.frameW, w, xwm.theme.frameW, bg);
	graph_fill_rect(frame_g, x+w-xwm.theme.frameW, y, xwm.theme.frameW, h, bg);

	int ol = hs(2);
	graph_fill_rect(frame_g, x, y, w, ol, 0xff000000);
	graph_fill_rect(frame_g, x, y, ol, h, 0xff000000);
	graph_fill_rect(frame_g, x, y+h-ol, w, ol, 0xff000000);
	graph_fill_rect(frame_g, x+w-ol, y, ol, h, 0xff000000);

	if(frameTLIcon)
		graph_blt_alpha(frameTLIcon, 0, 0, frameTLIcon->w, frameTLIcon->h,
			frame_g, x, y, frameTLIcon->w, frameTLIcon->h, 0xff);
	if(frameTRIcon)
		graph_blt_alpha(frameTRIcon, 0, 0, frameTRIcon->w, frameTRIcon->h,
			frame_g, x+w-frameTRIcon->w, y, frameTRIcon->w, frameTRIcon->h, 0xff);
	if(frameBLIcon)
		graph_blt_alpha(frameBLIcon, 0, 0, frameBLIcon->w, frameBLIcon->h,
			frame_g, x, y+h-frameBLIcon->h, frameBLIcon->w, frameBLIcon->h, 0xff);
	if(frameBRIcon)
		graph_blt_alpha(frameBRIcon, 0, 0, frameBRIcon->w, frameBRIcon->h,
			frame_g, x+w-frameBRIcon->w, y+h-frameBRIcon->h, frameBRIcon->w, frameBRIcon->h, 0xff);
	//shadow
	/*if(top) {
		graph_fill_rect(graph, x+w+xwm.theme.frameW, y, xwm.theme.frameW, h+xwm.theme.frameW, 0xaa000000);
		graph_fill_rect(graph, x, y+h+xwm.theme.frameW, w+xwm.theme.frameW*2, xwm.theme.frameW, 0xaa000000);
	}
	*/
}

void OpenLookWM::drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	if(xwm.pressed == XWM_PRESS_TITLE) {
		uint32_t dark, bright;
		graph_get_3d_color(bg, &dark, &bright);
		bg = dark;
		fg = bright;
	}

	uint32_t dark, bright;
	graph_get_3d_color(bg, &dark, &bright);

	gsize_t sz;
	font_text_size(info->title, font, xwm.theme.fontSize, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
	
	int pw = (r->w-sz.w)/2;
	int ph = (r->h-sz.h)/2;
	graph_fill_rect(g, r->x, r->y, r->w, r->h, bg);
	graph_draw_text_font(g, r->x+pw, r->y+ph, info->title, font, xwm.theme.fontSize, fg);//title

	//graph_line(g, r->x, r->y+r->h-3, r->x+r->w, r->y+r->h-3, dark);
	//graph_line(g, r->x, r->y+r->h-2, r->x+r->w, r->y+r->h-2, bright);
}

void OpenLookWM::onLoadTheme(void) {
	/*release the previous set first: updateTheme reloads icons on every
	  runtime theme/hidpi switch*/
	graph_t** icons[6] = {&frameTLIcon, &frameTRIcon, &frameBLIcon,
		&frameBRIcon, &frameCloseIcon, &frameMaxIcon};
	for(int i = 0; i < 6; i++) {
		if(*icons[i] != NULL) {
			graph_free(*icons[i]);
			*icons[i] = NULL;
		}
	}

	frameBLIcon = loadThemeIcon(xwm.theme_name, "icons/bottom_left.png");
	frameTLIcon = loadThemeIcon(xwm.theme_name, "icons/top_left.png");
	frameBRIcon = loadThemeIcon(xwm.theme_name, "icons/bottom_right.png");
	frameTRIcon = loadThemeIcon(xwm.theme_name, "icons/top_right.png");
	frameCloseIcon = loadThemeIcon(xwm.theme_name, "icons/button_down.png");
	frameMaxIcon = loadThemeIcon(xwm.theme_name, "icons/button_max.png");
}

OpenLookWM::~OpenLookWM(void) {
}

OpenLookWM::OpenLookWM(void) {
	frameTLIcon = NULL;
	frameTRIcon = NULL;
	frameBLIcon = NULL;
	frameBRIcon = NULL;
	frameCloseIcon = NULL;
	frameMaxIcon = NULL;
}