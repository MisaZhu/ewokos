#include "OpenCDEWM.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <graph/graph_ex.h>
#include <graph/graph_png.h>
#include <x++/X.h>
#include <x/x.h>
#include <stdlib.h>
#include <string.h>

using namespace Ewok;

/*SGI 4Dwm palette sampled from a reference IRIX desktop. The focused frame
  and title take the khaki "active" colour, unfocused ones a neutral gray;
  both share black outlines and black title text. The active colour comes
  from the theme so a theme.json can retint it, the inactive gray is fixed.*/
#define SGI_INACTIVE_BG 0xff828682
#define SGI_BLACK       0xff000000

/*logical (1x) decoration metrics, scaled to the display HiDPI factor so the
  molding keeps the same proportion as the reference on any density*/
#define SGI_FRAME_W 8
#define SGI_BEVEL   2
#define SGI_OUTLINE 1
/*checkerboard dither amplitudes: IRIX ran in 8-bit colour and stippled its
  surfaces. The molding stipples hard, unfocused gray faces stipple softly,
  the focused khaki title face stays solid (a dedicated palette entry).*/
#define SGI_DITHER_FRAME 26
#define SGI_DITHER_FACE  12

static inline int hs(int v) { return X::hidpiSize(v); }

static uint32_t shade(uint32_t c, int delta) {
	uint32_t r = 0;
	for(int shift = 16; shift >= 0; shift -= 8) {
		int v = (int)((c >> shift) & 0xff) + delta;
		if(v < 0) v = 0;
		if(v > 255) v = 255;
		r |= ((uint32_t)v << shift);
	}
	return 0xff000000 | r;
}

/*Fill a rect with a 1-logical-pixel checkerboard of two shades, the ordered
  dither IRIX used to fake intermediate colours on 8-bit displays. The grid
  phase is absolute so neighbouring bands line up. Writes pixels directly
  (clipped to the graph bounds and current clip) to stay cheap on the large
  title/frame surfaces that repaint on every content update.*/
static void ditherFill(graph_t* g, int x, int y, int w, int h,
		uint32_t c0, uint32_t c1) {
	grect_t r = {x, y, w, h};
	grect_t bounds = {0, 0, g->w, g->h};
	if(!grect_insect(&bounds, &r))
		return;
	if(g->clip.w > 0 && g->clip.h > 0) {
		grect_t c = g->clip;
		if(!grect_insect(&c, &r))
			return;
	}
	int cell = hs(1);
	if(cell < 1) cell = 1;
	for(int py = r.y; py < r.y + r.h; py++) {
		uint32_t* row = g->buffer + (uint32_t)py * g->w;
		int cy = py / cell;
		for(int px = r.x; px < r.x + r.w; px++)
			row[px] = (((px / cell) + cy) & 1) ? c1 : c0;
	}
}

/*Motif bevels are stronger than graph_get_3d_color's 2/3 - 4/3 spread: the
  highlight sits roughly halfway to white and the shadow at half the base,
  which matches the light/dark facets measured on the reference frame.*/
static void sgiBevel(uint32_t bg, uint32_t* bright, uint32_t* dark) {
	uint32_t br = 0, bd = 0;
	for(int shift = 16; shift >= 0; shift -= 8) {
		uint32_t c = (bg >> shift) & 0xff;
		uint32_t hi = c + (255 - c) * 55 / 100;
		uint32_t lo = c * 50 / 100;
		br |= (hi << shift);
		bd |= (lo << shift);
	}
	*bright = 0xff000000 | br;
	*dark = 0xff000000 | bd;
}

/*The raised molding ring: a flat gray band carrying a black outline on both
  its outer and inner edge and a multi-pixel bevel just inside each outline.
  On the top/left edges the outer bevel is light and the inner bevel dark;
  on the bottom/right edges it is reversed. Only the frameW-wide ring is
  painted, so the title band and client content already in frame_g survive.*/
static void motifFrame(graph_t* g, int x, int y, int w, int h,
		int frameW, uint32_t bg, uint32_t bright, uint32_t dark,
		bool resizable, int cornerZone) {
	int ol = hs(SGI_OUTLINE);
	int bv = hs(SGI_BEVEL);
	/*a thin frame_width setting shrinks the bevel first, then the outline,
	  so any width down to a single pixel still draws a ring instead of the
	  old all-or-nothing cutoff that left narrow borders invisible*/
	while(bv > 0 && frameW < 2*ol+2*bv+1)
		bv--;
	while(ol > 0 && frameW < 2*ol+2*bv+1)
		ol--;
	if(frameW < 1 || w <= frameW*2 || h <= frameW*2)
		return;

	/*stippled flat ring (four bands, corners belong to top/bottom)*/
	uint32_t lo = shade(bg, -SGI_DITHER_FRAME);
	uint32_t hi = shade(bg, SGI_DITHER_FRAME);
	ditherFill(g, x, y, w, frameW, hi, lo);
	ditherFill(g, x, y+h-frameW, w, frameW, hi, lo);
	ditherFill(g, x, y+frameW, frameW, h-frameW*2, hi, lo);
	ditherFill(g, x+w-frameW, y+frameW, frameW, h-frameW*2, hi, lo);

	/*outer black outline + outer raised bevel (light top/left)*/
	for(int i = 0; i < ol; i++)
		graph_rect(g, x+i, y+i, w-i*2, h-i*2, SGI_BLACK);
	for(int i = ol; i < ol+bv; i++)
		graph_box_3d(g, x+i, y+i, w-i*2, h-i*2, bright, dark);

	/*inner sunken bevel (dark top/left) + inner black outline around content*/
	for(int i = frameW-ol-bv; i < frameW-ol; i++)
		graph_box_3d(g, x+i, y+i, w-i*2, h-i*2, dark, bright);
	for(int i = frameW-ol; i < frameW; i++)
		graph_rect(g, x+i, y+i, w-i*2, h-i*2, SGI_BLACK);

	/*corner resize-zone divider ticks: a thin light dash on the inner half of
	  the molding (flat band + inner bevel, beside the client outline), set in
	  from the bottom corners by the title height so the notch lands exactly
	  on the corner resize hit area's edge (getResize sizes it titleH x titleH).
	  Kept off the dark outer bevel and only one logical pixel thick so it
	  reads as a subtle 4Dwm notch, not a stark white bar.
	  Only the bottom-left/bottom-right corners are marked - the top corners
	  carry no notch - and only on resizable windows.*/
	if(!resizable)
		return;
	int len = frameW - 2*ol - bv;
	if(len <= 0)
		return;
	int start = ol+bv;
	int zone = cornerZone;
	int th = hs(1);
	if(th < 1) th = 1;
	if(zone > w/2) zone = w/2;
	if(zone > h/2) zone = h/2;
	uint32_t tick = shade(bg, 70);
	/*bottom edge: vertical ticks; left & right edges: horizontal ticks,
	  all at the bottom-corner zone inset*/
	int xt[2] = {x+zone, x+w-zone-th};
	int yb = y+h-zone-th;
	for(int k = 0; k < 2; k++)
		graph_fill_rect(g, xt[k], y+h-frameW+ol, th, len, tick);    /*bottom*/
	graph_fill_rect(g, x+start, yb, len, th, tick);          /*left*/
	graph_fill_rect(g, x+w-frameW+ol, yb, len, th, tick);    /*right*/
}

/*A Motif push button: a thin black outer outline, a raised bevel a couple of
  pixels thick inside it, and a stippled face (solid when focused). The black
  border is what makes the button read as a distinct raised key on the title.*/
static void motifButton(graph_t* g, grect_t* r, uint32_t bg,
		uint32_t bright, uint32_t dark, bool top, bool pressed) {
	int ol = hs(SGI_OUTLINE);
	int bv = hs(SGI_BEVEL);
	if(bv > r->w/4) bv = r->w/4;
	if(bv > r->h/4) bv = r->h/4;
	if(bv < 1) bv = 1;
	/*pressed key: darker face and the bevel light/dark swapped, so the
	  button reads sunken until the pointer lifts*/
	uint32_t face = pressed ? shade(bg, -14) : bg;
	uint32_t hi = pressed ? dark : bright;
	uint32_t lo = pressed ? bright : dark;
	if(top)
		graph_fill_rect(g, r->x, r->y, r->w, r->h, face);
	else
		ditherFill(g, r->x, r->y, r->w, r->h,
				shade(face, SGI_DITHER_FACE), shade(face, -SGI_DITHER_FACE));
	for(int i = ol; i < ol+bv; i++)
		graph_box_3d(g, r->x+i, r->y+i, r->w-i*2, r->h-i*2, hi, lo);
	for(int i = 0; i < ol; i++)
		graph_rect(g, r->x+i, r->y+i, r->w-i*2, r->h-i*2, SGI_BLACK);
}

/*Render the title oblique (italic) the way 4Dwm does: draw the upright text
  into a transparent scratch canvas, then blit it back row by row with a
  horizontal shear so the top of each glyph leans right. Per-pixel glyph
  alpha is preserved by graph_blt_alpha, keeping the anti-aliased edges.*/
static void drawObliqueText(graph_t* g, int x, int y, const char* str,
		font_t* font, uint32_t size, uint32_t color) {
	if(str == NULL || str[0] == 0)
		return;
	gsize_t sz;
	font_text_size(str, font, size, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
	if(sz.w <= 0 || sz.h <= 0)
		return;

	const float slant = 0.22f;
	int maxOff = (int)((sz.h - 1) * slant) + 1;
	graph_t* tmp = graph_new(NULL, sz.w + maxOff, sz.h);
	if(tmp == NULL || tmp->buffer == NULL) {
		if(tmp != NULL) graph_free(tmp);
		graph_draw_text_font(g, x, y, str, font, size, color);
		return;
	}
	graph_clear(tmp, 0x00000000);
	graph_draw_text_font(tmp, maxOff, 0, str, font, size, color);
	for(int row = 0; row < (int)sz.h; row++) {
		int off = (int)((sz.h - 1 - row) * slant);
		graph_blt_alpha(tmp, maxOff, row, sz.w, 1,
				g, x+off, y+row, sz.w, 1, 0xff);
	}
	graph_free(tmp);
}

void OpenCDEWM::getColor(uint32_t *fg, uint32_t* bg, bool top) {
	*fg = SGI_BLACK;
	*bg = top ? xwm.theme.frameBGColor : SGI_INACTIVE_BG;
}

/*All xwm theme metrics (titleH/frameW/shadow/round) arrive already
  HiDPI-scaled from the theme loader, so getWinSpace reserves exactly the
  ring drawFrame paints and the shadow bands match, with no scaling here.
  The values stay settable: setup's Frame width / Shadow sliders drive
  them like any other theme. Motif keeps square corners: round forced 0.*/
void OpenCDEWM::updateTheme(bool loadFromX) {
	XWM::updateTheme(loadFromX);
	xwm.theme.round = 0;
}

/*The minimize button is a small square centred in the title band, sitting
  just left of the full-size maximize button (4Dwm draws it noticeably
  smaller than maximize, unlike the equal-size base layout).*/
void OpenCDEWM::getMin(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int titleH = (int)xwm.theme.titleH;
	int minSize = titleH - hs(8);
	if(minSize < hs(8))
		minSize = hs(8);
	int maxLeft = info->winr.w - titleH - frameW - shadow;
	rect->x = maxLeft - hs(3) - minSize;
	rect->y = frameW + (titleH - minSize)/2;
	rect->w = minSize;
	rect->h = minSize;
}

/*The corner resize hit area is a title-height square (plus the frame ring),
  matching the title band and the other frame buttons instead of the base
  class's fixed 20-logical-pixel grip. theme.titleH is already HiDPI-scaled
  by the theme loader, same as getMin/getMax above.*/
void OpenCDEWM::getResize(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int rszW = (int)xwm.theme.titleH;
	rect->x = info->winr.w - rszW - frameW - shadow;
	rect->y = info->winr.h - rszW - frameW - shadow;
	rect->w = rszW + frameW;
	rect->h = rszW + frameW;
}

/*4Dwm drags with a thin rubber-band outline, not the full molding. Keep it
  narrower than the theme frame_width xserverd restores around the drag rect,
  otherwise the outer ring of the outline would trail on the desktop.*/
void OpenCDEWM::drawDragFrame(graph_t* g, grect_t* r) {
	int wd = hs(2);
	graph_frame(g, r->x-wd, r->y-wd,
			r->w+wd*2, r->h+wd*2, wd, 0x88ffffff, false);
}

/*4Dwm resizes by grabbing the frame edges themselves; there is no separate
  corner grip drawn on top of the molding.*/
void OpenCDEWM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)g; (void)info; (void)r; (void)top;
}

/*Window-menu button: a raised face carrying an engraved horizontal dash.*/
void OpenCDEWM::drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	uint32_t bright, dark;
	sgiBevel(bg, &bright, &dark);

	motifButton(g, r, bg, bright, dark, top, xwm.pressed == XWM_PRESS_CLOSE);

	int dw = r->w - hs(10);
	if(dw < hs(6))
		dw = hs(6);
	int dh = hs(4);
	int dx = r->x + (r->w - dw)/2;
	int dy = r->y + (r->h - dh)/2;
	graph_fill_rect(g, dx, dy, dw, dh, dark);
	graph_box_3d(g, dx, dy, dw, dh, dark, bright);
}

/*Minimize: small raised face with a tiny hollow square outline in the centre
  (4Dwm draws an open square, not a filled dot).*/
void OpenCDEWM::drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	uint32_t bright, dark;
	sgiBevel(bg, &bright, &dark);

	motifButton(g, r, bg, bright, dark, top, xwm.pressed == XWM_PRESS_MIN);

	int s = hs(5);
	int cx = r->x + (r->w - s)/2;
	int cy = r->y + (r->h - s)/2;
	int ol = hs(SGI_OUTLINE);
	for(int i = 0; i < ol; i++)
		graph_rect(g, cx+i, cy+i, s-i*2, s-i*2, SGI_BLACK);
	graph_line(g, cx+ol, cy+s, cx+s, cy+s, bright);
	graph_line(g, cx+s, cy+ol, cx+s, cy+s, bright);
}

/*Maximize: raised face with an engraved square outline, heavier on the
  bottom/right like the reference glyph.*/
void OpenCDEWM::drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	uint32_t bright, dark;
	sgiBevel(bg, &bright, &dark);

	motifButton(g, r, bg, bright, dark, top, xwm.pressed == XWM_PRESS_MAX);

	int inset = hs(4);
	int gx = r->x + inset;
	int gy = r->y + inset;
	int gw = r->w - inset*2;
	int gh = r->h - inset*2;
	if(gw < hs(4) || gh < hs(4))
		return;
	int ol = hs(SGI_OUTLINE);
	for(int i = 0; i < ol; i++)
		graph_rect(g, gx+i, gy+i, gw-i*2, gh-i*2, SGI_BLACK);
	graph_line(g, gx, gy+gh-1, gx+gw-1, gy+gh-1, SGI_BLACK);
	graph_line(g, gx+gw-1, gy, gx+gw-1, gy+gh-1, SGI_BLACK);
	/*engraved highlight just outside the glyph's bottom/right, the way 4Dwm
	  catches light on the raised square's lower edge*/
	graph_line(g, gx+ol, gy+gh, gx+gw, gy+gh, bright);
	graph_line(g, gx+gw, gy+ol, gx+gw, gy+gh, bright);
}

void OpenCDEWM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g; (void)ws_g;
	if((info->style & XWIN_STYLE_NO_FRAME) != 0)
		return;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	uint32_t bright, dark;
	sgiBevel(bg, &bright, &dark);
	motifFrame(frame_g, r->x, r->y, r->w, r->h, (int)xwm.theme.frameW, bg, bright, dark,
			(info->style & XWIN_STYLE_NO_RESIZE) == 0, (int)xwm.theme.titleH);
}

void OpenCDEWM::drawTitle(graph_t* desktop_g, graph_t* frame_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	bool pressed = (xwm.pressed == XWM_PRESS_TITLE);
	if(pressed)
		bg = shade(bg, -18);
	uint32_t bright, dark;
	sgiBevel(bg, &bright, &dark);

	/*title face: solid khaki when focused, softly stippled gray otherwise,
	  then a raised bevel (no gradient); pressed sinks the bevel and darkens
	  the face so a held title reads as pushed in*/
	if(top)
		graph_fill_rect(frame_g, r->x, r->y, r->w, r->h, bg);
	else
		ditherFill(frame_g, r->x, r->y, r->w, r->h,
				shade(bg, SGI_DITHER_FACE), shade(bg, -SGI_DITHER_FACE));
	int bv = hs(SGI_BEVEL);
	for(int i = 0; i < bv; i++)
		graph_box_3d(frame_g, r->x+i, r->y+i, r->w-i*2, r->h-i*2,
				pressed ? dark : bright, pressed ? bright : dark);
	/*black separator along the title's bottom edge: 4Dwm sinks the title into
	  the client with a dark bevel followed by a hard black line*/
	int ol = hs(SGI_OUTLINE);
	for(int i = 0; i < ol; i++)
		graph_line(frame_g, r->x, r->y+r->h-1-i, r->x+r->w-1, r->y+r->h-1-i, SGI_BLACK);

	/*left-aligned oblique title, starting just past the window-menu button.
	  Clip to the band between the menu button and the minimize/maximize pair
	  so a long title never runs under the buttons.*/
	int titleH = (int)xwm.theme.titleH;
	int textX = r->x + titleH + hs(6);
	int clipW = r->w - titleH - 2*titleH - hs(6);
	if(clipW <= 0)
		return;

	grect_t savedClip = frame_g->clip;
	grect_t bounds = {0, 0, frame_g->w, frame_g->h};
	grect_t clip = {textX, r->y, clipW, r->h};
	if(grect_insect(&bounds, &clip)) {
		if(savedClip.w > 0 && savedClip.h > 0)
			grect_insect(&savedClip, &clip);
		frame_g->clip = clip;
	}

	gsize_t sz;
	font_text_size(info->title, font, xwm.theme.fontSize, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
	int textY = r->y + (r->h - (int)sz.h)/2;
	drawObliqueText(frame_g, textX, textY, info->title, font, xwm.theme.fontSize, fg);

	frame_g->clip = savedClip;
}

OpenCDEWM::~OpenCDEWM(void) {
}

OpenCDEWM::OpenCDEWM(void) {
	/*SGI 4Dwm defaults: khaki active frame, blue desktop, thick molding,
	  shadow/rounding off (the classic look; setup can raise the shadow),
	  no unfocused translucency.*/
	xwm.theme.desktopBGColor = 0xff4b729d;
	xwm.theme.desktopFGColor = 0xff6f92bd;
	xwm.theme.frameBGColor = 0xffa8a488;
	xwm.theme.frameFGColor = SGI_BLACK;
	xwm.theme.frameW = SGI_FRAME_W;
	xwm.theme.titleH = 22;
	xwm.theme.shadow = 0;
	xwm.theme.round = 0;
	xwm.theme.bgEffect = BG_EFFECT_NONE;
	xwm.theme.frameAlpha = false;
}