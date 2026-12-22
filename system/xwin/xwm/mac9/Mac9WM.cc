#include "Mac9WM.h"
#include <graph/graph_ex.h>
#include <graph/graph_png.h>
#include <x++/X.h>
#include <x/x.h>
#include <stdlib.h>
#include <string.h>

using namespace Ewok;

/*Mac OS 9 "Platinum" appearance, pixel-matched 1:1 against a clean System 9
  screenshot (SheepShaver, 1x). Frame ring, 7 logical px per side:
  left  = black(1) white(1) #ccc(2) #999(1) black(1) white(1);
  right = #aaa(1) black(1) white(1) #ccc(2) #999(1) black(2);
  top   = black(1) white(1) #ccc(2) then the title band;
  bottom= black(1) white(1) #ccc(2) #999(1) black(2).
  The inner triple lines run alongside the workspace only; their tops stagger
  into the title junction exactly like the reference: left #999 starts at the
  shadow row, left black at the separator row, left white at the workspace
  top; right white/black start at the separator row, right #aaa at the
  workspace top. The #999 shadow row spans left-#999..right-black, the black
  separator spans left-black..right-black. Bottom inner black/white rows run
  from the left black column into the grow box. Unfocused windows collapse
  the whole ring to #555 outline + #ddd face + a single #555 inner line and
  separator, no shadow row. Focused
  title: 1px white / #777 pinstripes between the
  close box and the collapse/zoom pair, a centered title on a solid #cccccc
  plate, a #999 shadow row and a hard black separator into the client. Each
  title button sits in an inset socket (gray top/left, white bottom/right,
  the white edges inset one px at their leading corners) and is a #222-ringed
  square with a raised inner bevel and a quantized diagonal aaa->fff gradient
  face (0x11 steps every two diagonal px). The socket is a fixed 13 logical
  px, vertically centred in the pinstripe band, flush against the inner
  triple lines on the left / the inner #aaa column on the right (its white
  right edge is exactly frameW from the window edge), and the frame side
  bands yield over the socket rows. Unfocused windows keep the
  frame but lose the white bevel, the stripes, the buttons and the shadow
  row; the title is plain #dddddd with gray text. The grow corner is a black-bordered, white-lined
  #cccccc face merging into the frame's flat band, carrying three staggered
  white/#777 diagonal ridges; the outer black outline is doubled on the
  bottom and right sides.*/
#define MAC9_BLACK      0xff000000
#define MAC9_FLAT       0xffcccccc
#define MAC9_CONTENT    0xffdddddd
#define MAC9_STRIPE_HI  0xffffffff
#define MAC9_STRIPE_LO  0xff777777
#define MAC9_BTN_RING   0xff222222   /* button ring + bars, not pure black */
#define MAC9_BEVEL_HI   0xffffffff
#define MAC9_BEVEL_LO   0xff888888
#define MAC9_FRAME_LO   0xff999999   /* left inner groove line / right bevel */
#define MAC9_FACE_LO    0xffaaaaaa   /* right inner line against the client */
#define MAC9_UNFOCUS    0xff555555   /* unfocused outline / inner / separator */
#define MAC9_INACT_TEXT 0xffa2a2a2
#define MAC9_SHADOW     0xff999999

/*logical (1x) metrics measured on the reference, scaled by the HiDPI factor*/
#define MAC9_FRAME_W    7
#define MAC9_TITLE_H    20
#define MAC9_STRIPE_H   12   /* pinstripe band height */
#define MAC9_BTN_SIDE   11   /* black-ringed button square */
#define MAC9_SOCK_SIDE  13   /* button + its inset socket */
#define MAC9_STRIPE_L   14   /* title-relative stripe start (after close) */
#define MAC9_STRIPE_R   32   /* stripe end inset from title right */
#define MAC9_GAP_CZ     16   /* collapse socket inset from title right */
#define MAC9_GAP_Z      0    /* zoom socket white edge meets the frame */
#define MAC9_GROW_SIDE  22   /* grow box corner span, frame bands included */

static inline int hs(int v) { return X::hidpiSize(v); }

/*Button socket metrics, 1:1 with the reference: the socket is a fixed 13
  logical px (the buttons do not grow with the title height) and sits
  vertically centred in the pinstripe band whose height drawTitle derives
  from titleH (sh_ = titleH - mb - 2t, mb = frameW - 6t). C truncation of
  the half difference reproduces the reference's flush-top placement when
  the socket is taller than the band (titleH 15).*/
static void mac9Socket(int frameW, int titleH, int* y, int* s) {
	int t = hs(1);
	if(t < 1) t = 1;
	int sy = frameW - 3*t;
	/*maximized / frameless windows carry no ring (frameW 0): the band starts
	  at the window edge itself, never above it, or the socket's top rows
	  would be clipped off-window*/
	if(sy < 0) sy = 0;
	int mb = sy - 3*t;
	if(mb < 0) mb = 0;
	int sh_ = titleH - mb - 2*t;
	if(sh_ < 1) sh_ = 1;
	int side = hs(MAC9_SOCK_SIDE);
	if(side > sh_+t) side = sh_+t;
	*y = sy + (sh_-side)/2;
	*s = side;
}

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
  exact thickness at any HiDPI scale, 1:1 with the clean 1x reference:
  outer black 1px top/left and 2px bottom/right; white bevel top/left (the
  top white stops at the right flat edge, the right #999 bevel starts one
  row lower); #ccc flat 2px; then the inner triple lines alongside the
  workspace with staggered tops merging into the shadow/separator rows.
  Unfocused: #555 outline, #ddd face, single #555 inner line + separator.*/
static void mac9Frame(graph_t* g, int x, int y, int w, int h,
		int frameW, uint32_t bg, bool top, int titleH, bool hasGrow,
		uint32_t notchBg) {
	int t = hs(1);
	if(t < 1) t = 1;
	if(frameW < 1 || w <= frameW*2 || h <= frameW*2)
		return;
	/*The ring thickness IS the theme frame width: the deco lines keep their
	  1px weight and the #ccc flat band absorbs whatever is left over, so
	  raising "frame width" widens the whole frame instead of fattening the
	  black outline (the client area edge is wsTop = frameW, so a fixed 7t
	  ring would leave the extra depth unpainted - an alpha frame buffer
	  reads that as a fat black band). At the reference's 7 logical rows
	  this degenerates to the measured ring (black, white, #ccc x2, #999,
	  black, white).*/
	int fw = frameW;
	uint32_t olc = top ? MAC9_BLACK : MAC9_UNFOCUS;
	uint32_t hi = top ? MAC9_BEVEL_HI : bg;
	uint32_t lo = top ? MAC9_FRAME_LO : bg;
	int wsTop = y + fw + titleH;
	int gs = hasGrow ? hs(MAC9_GROW_SIDE) : 0;
	int growL = x + w - gs;
	int growT = y + h - gs;
	int bBot = y + h - fw;     /* bottom inner row = client bottom edge */
	/*inner triple columns hug the client edge from outside; clamped so a very
	  small frame width cannot push them past the outer black/white*/
	int in3 = fw - 3*t;
	if(in3 < 2*t) in3 = 2*t;
	int rIn = fw;              /* right black column sits on the client edge */
	if(rIn < 3*t) rIn = 3*t;

	/*flat #ccc ring: the top band runs up to the title junction, sides and
	  bottom span the full ring depth. The side bands yield to the title
	  button sockets over their rows so the sockets (painted before the
	  frame) survive: the left band stops where the close socket starts and
	  the right band still covers the full ring because the zoom socket sits
	  left of it.*/
	int sockY = 0, sockS = 0;
	if(top && titleH > 0)
		mac9Socket(fw, titleH, &sockY, &sockS);
	int topBandH = fw - 3*t;       /* meets the title band's first row (sy) */
	if(topBandH < 2*t) topBandH = 2*t;
	if(titleH == 0) topBandH = fw; /* dock: no title band, run to the client */
	int lbT = y+topBandH, lbB = y+h-fw;
	int sT = y+sockY, sB = sT+sockS;
	if(sockS <= 0 || sB <= sT) sT = sB = 0;
	graph_fill_rect(g, x, y, w, topBandH, bg);
	graph_fill_rect(g, x, y+h-fw, w, fw, bg);
	/*left side band, split around the close socket*/
	int sockLX = fw - 3*t;   /* flat in front of the close socket */
	if(sockLX < 0) sockLX = 0;
	if(sT > 0) {
		if(sT < lbT) sT = lbT;
		if(sB > lbB) sB = lbB;
		if(sB > sT) {
			graph_fill_rect(g, x, lbT, fw, sT-lbT, bg);
			graph_fill_rect(g, x, sT, sockLX, sB-sT, bg);
			graph_fill_rect(g, x, sB, fw, lbB-sB, bg);
		} else
			graph_fill_rect(g, x, lbT, fw, lbB-lbT, bg);
	} else
		graph_fill_rect(g, x, lbT, fw, lbB-lbT, bg);
	/*right side band, split around the zoom socket; the socket rows keep
	  the full ring because the zoom white edge sits left of it*/
	if(sT > 0 && sB > sT) {
		graph_fill_rect(g, x+w-fw, lbT, fw, sT-lbT, bg);
		graph_fill_rect(g, x+w-fw, sT, fw, sB-sT, bg);
		graph_fill_rect(g, x+w-fw, sB, fw, lbB-sB, bg);
	} else
		graph_fill_rect(g, x+w-fw, lbT, fw, lbB-lbT, bg);

	/*outer black outline: 1px top/left, 2px bottom/right. Where a thin (1px)
	  side meets a thick (2px) side the thin one steps back so the corner
	  reads as raised (Platinum bevel): the top bar stops 1px short of the
	  right edge (top-right step) and the bottom bar's outer row is indented
	  2px at the left while still dying into the right edge (bottom-left
	  step). The bottom-right corner stays a solid L. Those two notch cells
	  are the desktop showing past the window's shaped edge, so they get the
	  real desktop colour (not the #ccc flat) - a gray block there reads as a
	  filling artefact instead of a transparent corner*/
	graph_fill_rect(g, x, y, w-t, t, olc);
	graph_fill_rect(g, x, y+h-2*t, w, t, olc);
	graph_fill_rect(g, x+2*t, y+h-t, w-2*t, t, olc);
	graph_fill_rect(g, x, y+t, t, h-3*t, olc);
	graph_fill_rect(g, x+w-2*t, y+t, 2*t, h-2*t, olc);
	/*notch cells: the thin top bar's step at the top-right and the outer
	  bottom row's indent at the bottom-left are outside the window's edge, so
	  paint the desktop colour there rather than leaving the flat band's #ccc*/
	graph_fill_rect(g, x+w-t, y, t, t, notchBg);
	graph_fill_rect(g, x, y+h-t, 2*t, t, notchBg);

	/*raised bevel: white top/left, #999 right/bottom; the top white wraps
	  over the inner columns but stops at the right flat edge, the right
	  #999 column starts one row lower and the bottom #999 row is indented
	  2px at both ends (reference corner steps: the row starts right after
	  the white left column and dies into the right #999 column, so the
	  outer black outline stays unbroken through both bottom corners)*/
	graph_fill_rect(g, x+t, y+t, w-4*t, t, hi);
	graph_fill_rect(g, x+t, y+t, t, h-4*t, hi);
	graph_fill_rect(g, x+w-3*t, y+2*t, t, h-5*t, lo);
	graph_fill_rect(g, x+2*t, y+h-3*t, w-4*t, t, lo);

	if(top) {
		/*left triple: #999 rises into the shadow row, black into the
		  separator row, white starts at the workspace top; all run down
		  into the bottom inner black row*/
		graph_fill_rect(g, x+in3, wsTop-3*t, t, (bBot+t)-(wsTop-3*t), MAC9_FRAME_LO);
		graph_fill_rect(g, x+in3+t, wsTop-2*t, t, (bBot+t)-(wsTop-2*t), MAC9_BLACK);
		graph_fill_rect(g, x+in3+2*t, wsTop-t, t, bBot-(wsTop-t), MAC9_BEVEL_HI);
		/*right triple mirrored: white/black rise into the separator row,
		  #aaa starts at the workspace top; with a grow box the lines stop
		  where its black border/white line take over, else they run into
		  the bottom inner rows*/
		int rW = hasGrow ? growT+t : bBot+t;
		int rB = hasGrow ? growT : bBot;
		int rA = hasGrow ? growT-t : bBot;
		graph_fill_rect(g, x+w-rIn+t, wsTop-t, t, (rW+t)-(wsTop-t), MAC9_BEVEL_HI);
		graph_fill_rect(g, x+w-rIn, wsTop-t, t, (rB+t)-(wsTop-t), MAC9_BLACK);
		graph_fill_rect(g, x+w-rIn-t, wsTop, t, (rA+t)-wsTop, MAC9_FACE_LO);
		/*bottom inner black/white rows from the left black column into
		  the grow box (or the right inner columns without one)*/
		int bB = hasGrow ? growL : x+w-rIn;
		int bW = hasGrow ? growL+t : x+w-rIn+t;
		graph_fill_rect(g, x+in3+t, bBot, (bB+t)-(x+in3+t), t, MAC9_BLACK);
		graph_fill_rect(g, x+in3+t, bBot+t, (bW+t)-(x+in3+t), t, MAC9_BEVEL_HI);
	} else {
		/*unfocused: single #555 inner line left/right/bottom, rising into
		  the separator row on the sides*/
		graph_fill_rect(g, x+in3+t, wsTop-t, t, (bBot+t)-(wsTop-t), MAC9_UNFOCUS);
		graph_fill_rect(g, x+w-rIn, wsTop-t, t, (bBot+t)-(wsTop-t), MAC9_UNFOCUS);
		graph_fill_rect(g, x+in3+t, bBot, (x+w-rIn+t)-(x+in3+t), t, MAC9_UNFOCUS);
	}

	/*client inset molding, top side: the reference wraps the workspace in a
	  three-row #999/black/white molding on the left and top edges (white
	  innermost), a #aaa/black/white molding on the right and a black/white
	  pair on the bottom. The top rows are the title junction of a titled
	  window and the top cap of a dock; they sit one row above wsTop so the
	  white row stays outside the client. Each row starts one column right of
	  the one above it (reference staircase: #999 from the #999 column, black
	  from the black column, white from the white column) and stops before
	  the right #aaa column, so the vertical lines stay unbroken through the
	  corner instead of the white row eating the black column's cell.*/
	if(top) {
		graph_fill_rect(g, x+in3, wsTop-3*t,
				(x+w-rIn+t)-(x+in3), t, MAC9_SHADOW);
		graph_fill_rect(g, x+in3+t, wsTop-2*t,
				(x+w-rIn+t)-(x+in3+t), t, MAC9_BLACK);
		graph_fill_rect(g, x+in3+2*t, wsTop-t,
				(x+w-rIn-t)-(x+in3+2*t), t, MAC9_BEVEL_HI);
	} else
		graph_fill_rect(g, x+in3+t, wsTop-t,
				(x+w-rIn+t)-(x+in3+t), t, olc);
}

/*Quantized diagonal gradient face, 1:1 with the reference: #aaa at the
  top-left stepping +0x11 every two diagonal pixels up to white (the
  Platinum "machined" inner square).*/
static void diagFace(graph_t* g, int x, int y, int w, int h, bool pressed) {
	int t = hs(1);
	if(t < 1) t = 1;
	for(int dy = 0; dy < h; dy++) {
		for(int dx = 0; dx < w; dx++) {
			int step = ((dx + dy)/t - 2)/2;
			if(step < 0) step = 0;
			int v = 0xaa + step*0x11;
			if(v > 0xff) v = 0xff;
			uint32_t c = 0xff000000 | ((uint32_t)v << 16) | ((uint32_t)v << 8) | (uint32_t)v;
			if(pressed)
				c = shade(c, -22);
			putClipped(g, x+dx, y+dy, c);
		}
	}
}

/*A Platinum title button drawn inside its 13x13 inset socket rect r:
  gray top/left + white bottom/right socket (the white edges inset one px at
  their leading corners), then a #222-ringed 11x11 square with a raised inner
  bevel and a gradient face. kind: 0 close (plain),
  1 collapse (one bar on the zoom top row), 2 zoom (two bars).*/
static void mac9Button(graph_t* g, grect_t* r, bool pressed, int kind) {
	int t = hs(1);
	if(t < 1) t = 1;
	/*the socket borders stop one px short at their leading corners
	  (reference inset); those two corner cells carry the flat face, so
	  paint them explicitly instead of letting stale buffer content show
	  through as a dark dot*/
	graph_fill_rect(g, r->x, r->y+r->h-t, t, t, MAC9_FLAT);
	graph_fill_rect(g, r->x+r->w-t, r->y, t, t, MAC9_FLAT);
	/*inset socket*/
	graph_fill_rect(g, r->x, r->y, r->w-t, t, MAC9_BEVEL_LO);
	graph_fill_rect(g, r->x, r->y, t, r->h-t, MAC9_BEVEL_LO);
	graph_fill_rect(g, r->x+t, r->y+r->h-t, r->w-t, t, MAC9_BEVEL_HI);
	graph_fill_rect(g, r->x+r->w-t, r->y+t, t, r->h-t, MAC9_BEVEL_HI);

	int bx = r->x+t, by = r->y+t, bw = r->w-2*t, bh = r->h-2*t;
	if(bw < 3*t || bh < 3*t)
		return;
	graph_fill_rect(g, bx, by, bw, bh, MAC9_FLAT);
	/*#222 outer ring, t thick*/
	graph_fill_rect(g, bx, by, bw, t, MAC9_BTN_RING);
	graph_fill_rect(g, bx, by+bh-t, bw, t, MAC9_BTN_RING);
	graph_fill_rect(g, bx, by, t, bh, MAC9_BTN_RING);
	graph_fill_rect(g, bx+bw-t, by, t, bh, MAC9_BTN_RING);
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
	/*the horizontal bars span the whole inner square (ix/iw), not just the
	  gradient face (fx/fw): stopping at the face leaves the bevel columns
	  uncovered so the bar reads as disconnected from the ring on both sides.
	  Edge-to-edge they meet the black ring and stay horizontally centered.
	  Vertically the collapse bar sits on the zoom box's TOP bar row (2/7),
	  exactly like the reference; the zoom pair straddles the face center.*/
	if(kind >= 1)
		graph_fill_rect(g, ix, fy + fh*2/7, iw, t, MAC9_BTN_RING);
	if(kind >= 2)
		graph_fill_rect(g, ix, fy + fh*4/7, iw, t, MAC9_BTN_RING);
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

/*Close box socket: flush against the left frame inner edge, fixed 13 logical
  px, vertically centred in the pinstripe band.*/
void Mac9WM::getClose(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int sy, s;
	mac9Socket(frameW, (int)xwm.theme.titleH, &sy, &s);
	rect->x = frameW - 3*hs(1);
	if(rect->x < 0) rect->x = 0; /*no ring: flush at the window edge*/
	rect->y = sy;
	rect->w = s;
	rect->h = s;
}

/*Zoom box socket: its white right edge lines up with the right inner #aaa
  column, exactly frameW from the window edge like the reference.*/
void Mac9WM::getMax(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int sy, s;
	mac9Socket(frameW, (int)xwm.theme.titleH, &sy, &s);
	rect->x = info->winr.w - frameW - shadow - s;
	rect->y = sy;
	rect->w = s;
	rect->h = s;
}

/*Collapse (window-shade) box socket: a few flat pixels left of the zoom box.*/
void Mac9WM::getMin(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int sy, s;
	mac9Socket(frameW, (int)xwm.theme.titleH, &sy, &s);
	rect->x = info->winr.w - frameW - shadow -
			hs(MAC9_GAP_CZ) - s;
	rect->y = sy;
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
	bool hasTitle = (info->style & XWIN_STYLE_NO_TITLE) == 0;
	bool hasGrow = hasTitle && (info->style & XWIN_STYLE_NO_RESIZE) == 0;
	mac9Frame(frame_g, r->x, r->y, r->w, r->h, (int)xwm.theme.frameW, bg, top,
			hasTitle ? (int)xwm.theme.titleH : 0, hasGrow, xwm.theme.desktopBGColor);
}

void Mac9WM::drawTitle(graph_t* desktop_g, graph_t* frame_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g;
	uint32_t fg, bg;
	getColor(&fg, &bg, top);
	bool pressed = (xwm.pressed == XWM_PRESS_TITLE);
	uint32_t face = pressed ? shade(bg, -16) : bg;
	int t = hs(1);
	if(t < 1) t = 1;

	/*the title band starts right below the top flat band (4 rows from the
	  window top), not at the full frame width: the reference stripes sit
	  flush under the flat #ccc rows. Maximized / frameless windows carry no
	  ring (r->y is 0), so the band starts at the window edge itself instead
	  of 3 rows above it - a negative origin would clip the stripes, the
	  sockets and the title ink off-window*/
	int sy = r->y - 3*t;
	if(sy < 0) sy = 0;
	graph_fill_rect(frame_g, r->x, sy, r->w, r->y + r->h - sy, face);

	/*the eye reads the whole grey bar between the outer black outline and the
	  client separator as the title bar: above the stripes sit the frame bevel
	  and the frame's flat band (frameW - t rows together). So the stripes start
	  right at the title top with no extra margin, and the band carries a bottom
	  flat margin that balances the bar: above = frameW - t, below = margin +
	  shadow row (focused only) + separator. r->y is the frame width, so the
	  margin derives from it and stays balanced at any title height. Unfocused
	  windows drop the shadow row, hence one row more margin.*/
	int mb = sy - (top ? 3 : 2)*t;
	if(mb < 0) mb = 0;
	/*the band fills what is left, so the title text (fontSize = titleH*2/3)
	  always fits inside it at any title height. The focused band gives the
	  last three rows to the #999/black/white junction molding*/
	int sh_ = r->h - mb - (top ? 3*t : t);
	if(sh_ < 1) sh_ = 1;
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

	/*shadow row (focused only) + hard black separator into the client; the
	  white junction row below them is painted by mac9Frame - except on
	  maximized / frameless windows, where the frame never runs (xwm.c skips
	  draw_frame at XWIN_STATE_MAX), so the title owns that row itself*/
	if(top) {
		graph_fill_rect(frame_g, r->x, r->y+r->h-3*t, r->w, t, MAC9_SHADOW);
		if(r->y <= 0)
			graph_fill_rect(frame_g, r->x, r->y+r->h-t, r->w, t, MAC9_BEVEL_HI);
	}
	graph_fill_rect(frame_g, r->x, r->y+r->h-(top ? 2*t : t), r->w, t, MAC9_BLACK);

	/*centered title on a solid plate interrupting the stripes, clipped to the
	  stripe region so a long title never runs under the buttons*/
	int leftLim = r->x + hs(MAC9_STRIPE_L);
	int rightLim = r->x + r->w - hs(MAC9_GAP_CZ) - hs(MAC9_SOCK_SIDE) + 2*t;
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
	/*clip to the stripe band itself (top at sy): r->y is 3px below the band
	  top, and a title with tall ink (S, t ascenders) would lose its top*/
	grect_t clip = {leftLim, sy, avail, sh_};
	if(grect_insect(&bounds, &clip)) {
		if(savedClip.w > 0 && savedClip.h > 0)
			grect_insect(&savedClip, &clip);
		frame_g->clip = clip;
	}
	/*centre the real glyph ink in the stripe band, not the line box: the line
	  box carries a descender the title ink usually lacks, so line-box centring
	  lands visibly high inside the pinstripes*/
	graph_draw_text_font_align(frame_g, leftLim, sy, avail, sh_,
			info->title, font, xwm.theme.fontSize, fg, FONT_ALIGN_CENTER);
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