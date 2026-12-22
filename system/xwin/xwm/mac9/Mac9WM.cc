#include "Mac9WM.h"
#include <graph/graph_ex.h>
#include <graph/graph_png.h>
#include <x++/X.h>
#include <x/x.h>
#include <stdlib.h>
#include <string.h>

using namespace Ewok;

/*Mac OS 9 "Platinum" appearance, pixel-matched against a System 9.2 desktop.
  Frame: a single black outer outline (1px top/left, 2px bottom/right), a
  white(top-left)/#999(bottom-right) bevel, a flat #cccccc band and a white
  inner line on the bottom/right only -- the top/left inner edge stays flat,
  with no gray inset line that would read as a redundant 3D molding. Focused
  title: 1px white / #777 pinstripes between the
  close box and the collapse/zoom pair, a centered title on a solid #cccccc
  plate, a #999 shadow row and a hard black separator into the client. Each
  title button sits in an inset socket (gray top/left, white bottom/right) and
  is a black-ringed square with a raised inner bevel and a smooth diagonal
  #aaa->white gradient face. Unfocused windows keep the frame but lose the
  white bevel, the stripes, the buttons and the shadow row; the title is plain
  #dddddd with gray text. The grow corner is a black-bordered, white-lined
  #cccccc face merging into the frame's flat band, carrying three staggered
  white/#777 diagonal ridges; the outer black outline is doubled on the
  bottom and right sides.*/
#define MAC9_BLACK      0xff000000
#define MAC9_FLAT       0xffcccccc
#define MAC9_CONTENT    0xffdddddd
#define MAC9_STRIPE_HI  0xffffffff
#define MAC9_STRIPE_LO  0xff777777
#define MAC9_BEVEL_HI   0xffffffff
#define MAC9_BEVEL_LO   0xff888888
#define MAC9_FRAME_LO   0xff999999   /* frame ring shade: soft, keeps it flat */
#define MAC9_FACE_LO    0xffaaaaaa   /* ridge shadow blended over the white tail */
#define MAC9_INACT_TEXT 0xff888888
#define MAC9_SHADOW     0xff999999

/*logical (1x) metrics measured on the reference, scaled by the HiDPI factor*/
#define MAC9_FRAME_W    5
#define MAC9_TITLE_H    20
#define MAC9_STRIPE_TOP 2    /* flat rows above the pinstripe band */
#define MAC9_STRIPE_H   12   /* pinstripe band height */
#define MAC9_BTN_SIDE   11   /* black-ringed button square */
#define MAC9_SOCK_SIDE  13   /* button + its inset socket */
#define MAC9_STRIPE_L   16   /* title-relative stripe start (after close) */
#define MAC9_STRIPE_R   34   /* stripe end inset from title right */
#define MAC9_GAP_CZ     16   /* collapse socket inset from title right */
#define MAC9_GAP_Z      0    /* zoom socket white edge meets the frame */
#define MAC9_GROW_SIDE  22   /* grow box corner span, frame bands included */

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

static void putClipped(graph_t* g, int x, int y, uint32_t c) {
	if(x < 0 || y < 0 || x >= g->w || y >= g->h)
		return;
	if(g->clip.w > 0 && g->clip.h > 0) {
		if(x < g->clip.x || y < g->clip.y ||
				x >= g->clip.x + g->clip.w || y >= g->clip.y + g->clip.h)
			return;
	}
	g->buffer[(uint32_t)y * g->w + x] = c;
}

/*The Platinum border ring, drawn as solid bands so every layer keeps its
  exact thickness at any HiDPI scale. The outer black outline is 1px on the
  top/left but 2px on the bottom/right, exactly like the reference; the inset
  inner edge therefore sits one pixel deeper on those two sides. Corner
  ownership follows the reference: the raised bevel's light top line wraps the
  top-right corner, the inset inner edge's light right line wraps the same
  corner from the other side. When unfocused the bevel's light side takes the
  flat band color so no white highlight shows.*/
static void mac9Frame(graph_t* g, int x, int y, int w, int h,
		int frameW, uint32_t bg, bool top) {
	int t = hs(1);
	if(t < 1) t = 1;
	int ol = t, ol2 = hs(2), bv = t;
	if(frameW < 1 || w <= frameW*2 || h <= frameW*2)
		return;

	graph_fill_rect(g, x, y, w, frameW, bg);
	graph_fill_rect(g, x, y+h-frameW, w, frameW, bg);
	graph_fill_rect(g, x, y+frameW, frameW, h-frameW*2, bg);
	graph_fill_rect(g, x+w-frameW, y+frameW, frameW, h-frameW*2, bg);

	/*outer black outline: 1px top/left, 2px bottom/right, square corners*/
	graph_fill_rect(g, x, y, w, ol, MAC9_BLACK);
	graph_fill_rect(g, x, y+h-ol2, w, ol2, MAC9_BLACK);
	graph_fill_rect(g, x, y+ol, ol, h-ol-ol2, MAC9_BLACK);
	graph_fill_rect(g, x+w-ol2, y+ol, ol2, h-ol-ol2, MAC9_BLACK);

	/*raised bevel: light top/left, soft dark bottom/right; the light top
	  line owns the top-right corner, the dark bottom owns bottom-left*/
	uint32_t hi = top ? MAC9_BEVEL_HI : bg;
	int bx = x+ol, by = y+ol, bw = w-ol-ol2, bh = h-ol-ol2;
	graph_fill_rect(g, bx, by, bw, bv, hi);
	graph_fill_rect(g, bx, by+bv, bv, bh-bv, hi);
	graph_fill_rect(g, bx+bw-bv, by+bv, bv, bh-bv, MAC9_FRAME_LO);
	graph_fill_rect(g, bx, by+bh-bv, bw, bv, MAC9_FRAME_LO);

	/*inner edge: a white line one pixel deep on the bottom/right (frameW,
	  because of the doubled outer outline); the white right line owns the
	  top-right corner, the white bottom owns bottom-left. The top/left inner
	  edge stays flat band color -- no gray inset line, which would read as a
	  redundant 3D molding. Both white lines stop where the grow box takes
	  over the bottom-right corner, exactly like the reference.*/
	int it = frameW - t;
	int ib = frameW;
	int gs = hs(MAC9_GROW_SIDE);
	graph_fill_rect(g, x+w-ib-t, y+it, t, h-it-gs+2*t, MAC9_BEVEL_HI);
	graph_fill_rect(g, x+it, y+h-ib-t, w-it-gs+2*t, t, MAC9_BEVEL_HI);
}

/*Smooth diagonal gradient face, #aaa at the top-left fading to white at the
  bottom-right (the Platinum "machined" inner square).*/
static void diagFace(graph_t* g, int x, int y, int w, int h, bool pressed) {
	int span = w + h - 2;
	if(span < 1) span = 1;
	for(int dy = 0; dy < h; dy++) {
		for(int dx = 0; dx < w; dx++) {
			int v = 0xaa + (dx + dy) * 0x55 / span;
			if(v > 0xff) v = 0xff;
			uint32_t c = 0xff000000 | ((uint32_t)v << 16) | ((uint32_t)v << 8) | (uint32_t)v;
			if(pressed)
				c = shade(c, -22);
			putClipped(g, x+dx, y+dy, c);
		}
	}
}

/*A Platinum title button drawn inside its 13x13 inset socket rect r:
  gray top/left + white bottom/right socket, then a black-ringed 11x11 square
  with a raised inner bevel and a gradient face. kind: 0 close (plain),
  1 collapse (one mid line), 2 zoom (two lines).*/
static void mac9Button(graph_t* g, grect_t* r, bool pressed, int kind) {
	int t = hs(1);
	if(t < 1) t = 1;
	/*inset socket*/
	graph_fill_rect(g, r->x, r->y, r->w, t, MAC9_BEVEL_LO);
	graph_fill_rect(g, r->x, r->y, t, r->h, MAC9_BEVEL_LO);
	graph_fill_rect(g, r->x, r->y+r->h-t, r->w, t, MAC9_BEVEL_HI);
	graph_fill_rect(g, r->x+r->w-t, r->y, t, r->h, MAC9_BEVEL_HI);

	int bx = r->x+t, by = r->y+t, bw = r->w-2*t, bh = r->h-2*t;
	if(bw < 3*t || bh < 3*t)
		return;
	graph_fill_rect(g, bx, by, bw, bh, MAC9_FLAT);
	/*black outer ring, t thick*/
	graph_fill_rect(g, bx, by, bw, t, MAC9_BLACK);
	graph_fill_rect(g, bx, by+bh-t, bw, t, MAC9_BLACK);
	graph_fill_rect(g, bx, by, t, bh, MAC9_BLACK);
	graph_fill_rect(g, bx+bw-t, by, t, bh, MAC9_BLACK);
	/*raised inner bevel, t thick*/
	int ix = bx+t, iy = by+t, iw = bw-2*t, ih = bh-2*t;
	uint32_t bhi = pressed ? MAC9_BEVEL_LO : MAC9_FLAT;
	uint32_t blo = pressed ? MAC9_FLAT : MAC9_BEVEL_LO;
	graph_fill_rect(g, ix, iy, iw, t, bhi);
	graph_fill_rect(g, ix, iy, t, ih, bhi);
	graph_fill_rect(g, ix, iy+ih-t, iw, t, blo);
	graph_fill_rect(g, ix+iw-t, iy, t, ih, blo);
	int fx = ix+t, fy = iy+t, fw = iw-2*t, fh = ih-2*t;
	if(fw < 2 || fh < 2)
		return;
	diagFace(g, fx, fy, fw, fh, pressed);
	if(kind >= 1)
		graph_fill_rect(g, fx, fy + fh*2/7, fw, t, MAC9_BLACK);
	if(kind >= 2)
		graph_fill_rect(g, fx, fy + fh*4/7, fw, t, MAC9_BLACK);
}

void Mac9WM::getColor(uint32_t *fg, uint32_t* bg, bool top) {
	*fg = top ? MAC9_BLACK : MAC9_INACT_TEXT;
	*bg = top ? xwm.theme.frameBGColor : MAC9_CONTENT;
}

void Mac9WM::updateTheme(bool loadFromX) {
	XWM::updateTheme(loadFromX);
	xwm.theme.round = 0;
}

graph_t* Mac9WM::genDesktopPattern(void) {
	return NULL;
}

/*Close box socket: flush against the left frame inner edge, top at the start
  of the pinstripe band.*/
void Mac9WM::getClose(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int s = hs(MAC9_SOCK_SIDE);
	rect->x = frameW - hs(1);
	rect->y = frameW + hs(MAC9_STRIPE_TOP);
	rect->w = s;
	rect->h = s;
}

/*Zoom box socket: its white right edge meets the right frame inner edge.*/
void Mac9WM::getMax(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int s = hs(MAC9_SOCK_SIDE);
	rect->x = info->winr.w - frameW - shadow - s + hs(1);
	rect->y = frameW + hs(MAC9_STRIPE_TOP);
	rect->w = s;
	rect->h = s;
}

/*Collapse (window-shade) box socket: a few flat pixels left of the zoom box.*/
void Mac9WM::getMin(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int s = hs(MAC9_SOCK_SIDE);
	rect->x = info->winr.w - frameW - shadow - hs(MAC9_GAP_CZ) - s + hs(1);
	rect->y = frameW + hs(MAC9_STRIPE_TOP);
	rect->w = s;
	rect->h = s;
}

void Mac9WM::getResize(xinfo_t* info, grect_t* rect) {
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

void Mac9WM::drawDragFrame(graph_t* g, grect_t* r) {
	int wd = hs(1);
	if(wd < 1) wd = 1;
	graph_frame(g, r->x-wd, r->y-wd,
			r->w+wd*2, r->h+wd*2, wd, 0xff707070, false);
}

/*The grow corner, pixel-matched to the reference: a 16x16 black top/left
  border, a white line just inside it, and a flat #cccccc face that runs right
  into the frame's flat band (swallowing the inner white line over its span).
  Three staggered ridges cross the face, each a "/" with a two-pixel-wide top
  and a five-pixel diagonal tail; a #777 shadow stroke runs two pixels to the
  right of the tail and the shadow pixel just below the tail blends to #aaaaaa.
  Only the bottom-right corner is marked; the mirrored bottom-left dispatch is
  skipped.*/
void Mac9WM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	if(!top)
		return;
	if(r->x + r->w/2 < info->winr.w/2)
		return;
	int t = hs(1);
	if(t < 1) t = 1;
	int W = info->winr.w, H = info->winr.h;

	/*black border: left column runs from the top row down to the client's
	  bottom edge row, top row stops before the frame's inner white column*/
	graph_fill_rect(g, W-hs(22), H-hs(22), t, hs(16), MAC9_BLACK);
	graph_fill_rect(g, W-hs(22), H-hs(22), hs(16), t, MAC9_BLACK);
	/*white line just inside the black border; the left line runs down to
	  the frame's inner white row, the top row stops at the inner white col*/
	graph_fill_rect(g, W-hs(21), H-hs(21), hs(16), t, MAC9_BEVEL_HI);
	graph_fill_rect(g, W-hs(21), H-hs(21), t, hs(16), MAC9_BEVEL_HI);
	/*flat face merging with the frame flat band on the right and covering
	  the client edge rows at the bottom, like the reference*/
	graph_fill_rect(g, W-hs(20), H-hs(20), hs(17), hs(15), MAC9_FLAT);

	/*three ridges staggered by two pixels down-right; every logical pixel
	  is a t x t block so the strokes keep their weight at any HiDPI scale*/
	for(int s = 0; s < 3; s++) {
		int ox = hs(2*s), oy = hs(2*s);
		/*two-pixel-wide white top*/
		graph_fill_rect(g, W-hs(13)+ox, H-hs(18)+oy, t, t, MAC9_STRIPE_HI);
		graph_fill_rect(g, W-hs(12)+ox, H-hs(18)+oy, t, t, MAC9_STRIPE_HI);
		/*five-pixel white diagonal tail with a #777 shadow two pixels right*/
		for(int i = 1; i <= 5; i++) {
			int wx = W-hs(13+i)+ox, wy = H-hs(18-i)+oy;
			graph_fill_rect(g, wx, wy, t, t, MAC9_STRIPE_HI);
			graph_fill_rect(g, wx+hs(2), wy, t, t, MAC9_STRIPE_LO);
		}
		/*last shadow pixel and the #aaaaaa blend just below the tail*/
		graph_fill_rect(g, W-hs(17)+ox, H-hs(12)+oy, t, t, MAC9_STRIPE_LO);
		graph_fill_rect(g, W-hs(18)+ox, H-hs(12)+oy, t, t, MAC9_FACE_LO);
	}
}

void Mac9WM::drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(!top)
		return;
	mac9Button(g, r, xwm.pressed == XWM_PRESS_CLOSE, 0);
}

void Mac9WM::drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(!top)
		return;
	mac9Button(g, r, xwm.pressed == XWM_PRESS_MIN, 1);
}

void Mac9WM::drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	if(!top)
		return;
	mac9Button(g, r, xwm.pressed == XWM_PRESS_MAX, 2);
}

void Mac9WM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g; (void)ws_g;
	if((info->style & XWIN_STYLE_NO_FRAME) != 0)
		return;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	mac9Frame(frame_g, r->x, r->y, r->w, r->h, (int)xwm.theme.frameW, bg, top);
}

void Mac9WM::drawTitle(graph_t* desktop_g, graph_t* frame_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	bool pressed = (xwm.pressed == XWM_PRESS_TITLE);
	uint32_t face = pressed ? shade(bg, -16) : bg;
	int t = hs(1);
	if(t < 1) t = 1;

	graph_fill_rect(frame_g, r->x, r->y, r->w, r->h, face);

	int sy = r->y + hs(MAC9_STRIPE_TOP);
	int sh_ = hs(MAC9_STRIPE_H);
	if(top && !pressed) {
		/*pinstripes only between the close box and the collapse/zoom pair*/
		int sx = r->x + hs(MAC9_STRIPE_L);
		int sw = r->w - hs(MAC9_STRIPE_L) - hs(MAC9_STRIPE_R);
		if(sw > 0) {
			for(int yy = sy; yy < sy + sh_; yy += t) {
				uint32_t c = (((yy - sy)/t) & 1) ? MAC9_STRIPE_LO : MAC9_STRIPE_HI;
				graph_fill_rect(frame_g, sx, yy, sw, t, c);
			}
		}
	}

	/*shadow row (focused only) + hard black separator into the client*/
	if(top)
		graph_fill_rect(frame_g, r->x, r->y+r->h-2*t, r->w, t, MAC9_SHADOW);
	graph_fill_rect(frame_g, r->x, r->y+r->h-t, r->w, t, MAC9_BLACK);

	/*centered title on a solid plate interrupting the stripes, clipped to the
	  stripe region so a long title never runs under the buttons*/
	int leftLim = r->x + hs(MAC9_STRIPE_L);
	int rightLim = r->x + r->w - hs(MAC9_GAP_CZ) - hs(MAC9_SOCK_SIDE);
	if(rightLim <= leftLim)
		return;

	gsize_t sz;
	font_text_size(info->title, font, xwm.theme.fontSize, (uint32_t*)&sz.w, (uint32_t*)&sz.h);
	if(sz.w <= 0 || sz.h <= 0)
		return;

	int avail = rightLim - leftLim;
	int plateW = (int)sz.w + hs(6);
	if(plateW > avail) plateW = avail;
	int plateX = leftLim + (avail - plateW)/2;
	graph_fill_rect(frame_g, plateX, sy, plateW, sh_, face);

	grect_t savedClip = frame_g->clip;
	grect_t bounds = {0, 0, frame_g->w, frame_g->h};
	grect_t clip = {leftLim, r->y, avail, r->h};
	if(grect_insect(&bounds, &clip)) {
		if(savedClip.w > 0 && savedClip.h > 0)
			grect_insect(&savedClip, &clip);
		frame_g->clip = clip;
	}
	int textX = leftLim + (avail - (int)sz.w)/2;
	int textY = r->y + (r->h - (int)sz.h)/2;
	graph_draw_text_font(frame_g, textX, textY, info->title, font, xwm.theme.fontSize, fg);
	frame_g->clip = savedClip;
}

Mac9WM::~Mac9WM(void) {
}

Mac9WM::Mac9WM(void) {
	xwm.theme.desktopBGColor = 0xff636398;
	xwm.theme.desktopFGColor = 0xff7d7db0;
	xwm.theme.frameBGColor = MAC9_FLAT;
	xwm.theme.frameFGColor = MAC9_BLACK;
	xwm.theme.frameW = MAC9_FRAME_W;
	xwm.theme.titleH = MAC9_TITLE_H;
	xwm.theme.shadow = 0;
	xwm.theme.round = 0;
	xwm.theme.bgEffect = BG_EFFECT_NONE;
	/*frameAlpha makes xserverd keep the client pixels inside frame_g so the
	  grow box can sit over the content corner like the real size box; with
	  round/shadow at 0 the ring itself stays fully opaque*/
	xwm.theme.frameAlpha = true;
}