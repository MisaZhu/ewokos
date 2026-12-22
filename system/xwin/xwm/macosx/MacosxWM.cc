#include "MacosxWM.h"
#include <graph/graph_ex.h>
#include <x++/X.h>
#include <x/x.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

using namespace Ewok;

/*Mac OS X "Aqua" appearance, matched against a 10.3-era desktop. Title: a
  pinstriped band (alternating white / #e2e2e2 rows) washed by a vertical
  gradient so the top reads bright and the bottom settles near #c6c6c6, a
  hard #8c8c8c separator into the client, and the title centered in black.
  The three gel buttons sit at the top-left: red close, amber minimize,
  green zoom, each a sphere with a dark rim, a bright top, a saturated
  bottom, a white specular blob and a faint bottom glow; unfocused windows
  turn them to gray gel. The border ring is a light #e9e9e9 band under a
  1px #7a7a7a outline with a gradient bottom strip; only the TOP corners
  are rounded (Aqua keeps the bottom corners square), cut with cached
  supersampled quarter-disk masks after every other stroke. The grow box
  is three embossed diagonal ridges at the bottom-right. The desktop is a
  procedural flowing Aqua blue, fit-scaled to the display by drawDesktop.*/
#define AQUA_TITLE_H    22
#define AQUA_FRAME_W    4
#define AQUA_SHADOW     8
#define AQUA_ROUND      5
#define AQUA_BTN_D      13   /* gel button diameter */
#define AQUA_BTN_GAP    20   /* button center-to-center spacing */
#define AQUA_BTN_X0     10   /* first button center inset from the frame */
#define AQUA_GROW_SIDE  16   /* grow box corner span */

#define AQUA_CLOSE      0xffe24a42
#define AQUA_MIN        0xfff2b02e
#define AQUA_MAX        0xff43c73f
#define AQUA_INACT_GEL  0xffc9c9c9
#define AQUA_INACT_TEXT 0xff8a8a8a

/*logical (1x) metrics scaled by the HiDPI factor*/
static inline int hs(int v) { return X::hidpiSize(v); }

/*title internals scale with the ACTUAL title band height (HiDPI plus the
  user's Title height setting) so the buttons and margins stay proportional
  instead of overflowing the band at a custom title height*/
static inline int tm(int th, int v) { return th * v / AQUA_TITLE_H; }

static inline uint32_t gray(int v) {
	if(v < 0) v = 0;
	if(v > 255) v = 255;
	return 0xff000000 | ((uint32_t)v << 16) | ((uint32_t)v << 8) | (uint32_t)v;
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

static uint32_t mixc(uint32_t a, uint32_t b, int t) { /*t: 0..256 toward b*/
	uint32_t r = 0;
	for(int shift = 16; shift >= 0; shift -= 8) {
		int va = (a >> shift) & 0xff;
		int vb = (b >> shift) & 0xff;
		int v = va + (vb - va) * t / 256;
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

/*src-over blend of an opaque color onto the existing pixel, coverage 0..256*/
static void blendClipped(graph_t* g, int x, int y, uint32_t c, int cov) {
	if(cov <= 0)
		return;
	if(x < 0 || y < 0 || x >= g->w || y >= g->h)
		return;
	if(g->clip.w > 0 && g->clip.h > 0) {
		if(x < g->clip.x || y < g->clip.y ||
				x >= g->clip.x + g->clip.w || y >= g->clip.y + g->clip.h)
			return;
	}
	if(cov >= 256) {
		g->buffer[(uint32_t)y * g->w + x] = c;
		return;
	}
	uint32_t dst = g->buffer[(uint32_t)y * g->w + x];
	g->buffer[(uint32_t)y * g->w + x] = mixc(dst, c, cov);
}

/*One Aqua gel button inside rect r. base is the saturated gel color; an
  unfocused window passes the gray gel instead. pressed darkens the whole
  sphere and reveals the glyph (Aqua shows glyphs on hover; the pressed
  state is the closest feedback the frame protocol carries). kind: 0 close
  (x), 1 minimize (-), 2 zoom (+).*/
static void aquaButton(graph_t* g, grect_t* r, uint32_t base, bool pressed, int kind) {
	float cx = (float)r->x + (float)r->w * 0.5f;
	float cy = (float)r->y + (float)r->h * 0.5f;
	float rad = (float)r->w * 0.5f;
	if(rad < 2.0f)
		return;
	int t = hs(1);
	if(t < 1) t = 1;
	float rimW = (float)t * 1.2f;
	if(rimW < 1.0f) rimW = 1.0f;

	uint32_t rim = shade(base, -80);
	uint32_t top = mixc(base, 0xffffffff, 165);
	uint32_t bot = shade(base, -38);
	if(pressed) {
		rim = shade(rim, -30);
		top = shade(top, -46);
		bot = shade(bot, -46);
	}

	int x0 = (int)(cx - rad) - 1, x1 = (int)(cx + rad) + 1;
	int y0 = (int)(cy - rad) - 1, y1 = (int)(cy + rad) + 1;
	for(int y = y0; y <= y1; y++) {
		for(int x = x0; x <= x1; x++) {
			float dx = (float)x + 0.5f - cx;
			float dy = (float)y + 0.5f - cy;
			float d = sqrtf(dx*dx + dy*dy);
			float covf = rad + 0.5f - d;
			if(covf <= 0.0f)
				continue;
			int cov = covf >= 1.0f ? 256 : (int)(covf * 256.0f);

			uint32_t c;
			if(d > rad - rimW) {
				c = rim;
			}
			else {
				float vt = (dy + rad) / (2.0f * rad);
				if(vt < 0.0f) vt = 0.0f;
				if(vt > 1.0f) vt = 1.0f;
				c = mixc(top, bot, (int)(vt * 256.0f));
				/*specular blob: a soft white ellipse across the top*/
				float ex = dx / (rad * 0.62f);
				float ey = (dy + rad * 0.45f) / (rad * 0.38f);
				float e = ex*ex + ey*ey;
				if(e < 1.0f) {
					int sa = (int)((1.0f - e) * (pressed ? 90.0f : 210.0f));
					c = mixc(c, 0xffffffff, sa);
				}
				/*faint gel glow hugging the bottom inner edge*/
				if(dy > rad * 0.30f && d > rad * 0.55f && d < rad - rimW) {
					float gf = (dy - rad * 0.30f) / (rad * 0.70f);
					int ga = (int)(gf * (pressed ? 20.0f : 55.0f));
					c = mixc(c, 0xffffffff, ga);
				}
			}
			blendClipped(g, x, y, c, cov);
		}
	}

	if(!pressed)
		return;
	/*glyph in a deep shade of the gel, sized to the sphere*/
	uint32_t gc = shade(base, -115);
	float gs = rad * 0.42f;
	int lw = t;
	if(kind == 0) {
		for(int k = -(int)gs; k <= (int)gs; k++) {
			for(int w = 0; w < lw; w++) {
				putClipped(g, (int)cx + k, (int)cy + k + w, gc);
				putClipped(g, (int)cx + k, (int)cy - k + w, gc);
			}
		}
	}
	else if(kind == 1) {
		graph_fill_rect(g, (int)(cx - gs), (int)cy - lw/2, (int)(gs*2), lw, gc);
	}
	else {
		graph_fill_rect(g, (int)(cx - gs), (int)cy - lw/2, (int)(gs*2), lw, gc);
		graph_fill_rect(g, (int)cx - lw/2, (int)(cy - gs), lw, (int)(gs*2), gc);
	}
}

/*16x16 subpixel coverage of the annulus r0..r1 around (cx,cy); cached per
  geometry so the dense grid costs nothing per frame (same scheme MisaWM
  uses). r0=0 fills a plain disk.*/
static void fillCoverage(graph_t* mask, int cx, int cy, float r0, float r1) {
	float ro2 = r1 * r1;
	float ri2 = r0 * r0;
	int size = mask->w;
	for(int py = 0; py < size; py++) {
		float y0 = (float)(py - cy);
		for(int px = 0; px < size; px++) {
			float x0 = (float)(px - cx);
			int covered = 0;
			for(int sy = 0; sy < 16; sy++) {
				float y = y0 + ((float)sy + 0.5f) * 0.0625f;
				float y2 = y * y;
				for(int sx = 0; sx < 16; sx++) {
					float x = x0 + ((float)sx + 0.5f) * 0.0625f;
					float d2 = x * x + y2;
					if(d2 <= ro2 && d2 >= ri2)
						covered++;
				}
			}
			uint32_t a = (uint32_t)(covered * 255 / 256);
			mask->buffer[py * size + px] = (a << 24) | 0x00ffffff;
		}
	}
}

void MacosxWM::cutTopCorners(graph_t* frame_g, grect_t* fr, bool top, bool hasTitle) {
	/*NO_TITLE windows (the dock shelf) keep square corners on all four
	  corners; rounding belongs to titled windows only*/
	if(!hasTitle)
		return;
	int r = (int)xwm.theme.round;
	if(r <= 0 || fr->w < 2*r || fr->h < r)
		return;
	int fw = (int)xwm.theme.frameW;
	int t = hs(1);
	if(t < 1) t = 1;
	if(t > r) t = r;
	/*concentric inner boundary: the border wraps the corner at uniform
	  thickness; when round <= frameW the inner radius vanishes and the
	  square inner corner already sits inside the band*/
	float ri = (float)(r - fw);
	if(ri < 0) ri = 0;
	if(cornerMaskSize != r || cornerMaskFw != fw) {
		for(int i = 0; i < 2; i++) {
			if(cornerMask[i] != NULL) graph_free(cornerMask[i]);
			cornerMask[i] = NULL;
			if(cornerRing[i] != NULL) graph_free(cornerRing[i]);
			cornerRing[i] = NULL;
			if(cornerInner[i] != NULL) graph_free(cornerInner[i]);
			cornerInner[i] = NULL;
			if(cornerLine[i] != NULL) graph_free(cornerLine[i]);
			cornerLine[i] = NULL;
		}
		cornerMaskSize = r;
		cornerMaskFw = fw;
	}
	for(int i = 0; i < 2; i++) {
		if(cornerMask[i] != NULL && cornerRing[i] != NULL &&
				cornerInner[i] != NULL && cornerLine[i] != NULL)
			continue;
		if(cornerMask[i] == NULL) cornerMask[i] = graph_new(NULL, r, r);
		if(cornerRing[i] == NULL) cornerRing[i] = graph_new(NULL, r, r);
		if(cornerInner[i] == NULL) cornerInner[i] = graph_new(NULL, r, r);
		if(cornerLine[i] == NULL) cornerLine[i] = graph_new(NULL, r, r);
		if(cornerMask[i] == NULL || cornerMask[i]->buffer == NULL ||
				cornerRing[i] == NULL || cornerRing[i]->buffer == NULL ||
				cornerInner[i] == NULL || cornerInner[i]->buffer == NULL ||
				cornerLine[i] == NULL || cornerLine[i]->buffer == NULL)
			return;
		/*mask 0 keeps the disk centered at (r,r): the top-left corner;
		  mask 1 centers it at (0,r): the top-right corner*/
		int cx = i == 0 ? r : 0;
		fillCoverage(cornerMask[i], cx, r, 0, (float)r);
		fillCoverage(cornerRing[i], cx, r, (float)(r - t), (float)r);
		fillCoverage(cornerInner[i], cx, r, 0, ri);
		fillCoverage(cornerLine[i], cx, r, ri, ri + (float)t);
	}
	/*Aqua rounds only the top corners; the bottom stays square, so the
	  bottom ring pixels keep their full alpha and the compositor's
	  frame_alpha corner blend copies them opaquely*/
	graph_blt_alpha_mask(cornerMask[0], 0, 0, r, r, frame_g, fr->x, fr->y, r, r);
	graph_blt_alpha_mask(cornerMask[1], 0, 0, r, r, frame_g, fr->x + fr->w - r, fr->y, r, r);

	/*composite the corner square concentrically: between the outer and the
	  inner arc the border band wraps at uniform thickness (over whatever
	  title/content pixels sit there - a square inner corner against a round
	  outer arc pinches the band into a wedge), the inner definition line
	  follows the inner arc for frameless-title windows (dock), and the
	  outer outline is re-stroked along the outer arc so the rounded corner
	  reads complete. Fractions are relative to the surviving alpha so the
	  AA edge stays translucent.*/
	uint32_t outline = top ? 0xff7a7a7a : 0xffa9a9a9;
	uint32_t band = top ? 0xffe9e9e9 : 0xfff2f2f2;
	for(int i = 0; i < 2; i++) {
		int ox = (i == 0) ? fr->x : fr->x + fr->w - r;
		for(int py = 0; py < r; py++) {
			uint32_t* row = frame_g->buffer + (uint32_t)(fr->y + py) * frame_g->w + ox;
			const uint32_t* ring = cornerRing[i]->buffer + (uint32_t)py * r;
			const uint32_t* inner = cornerInner[i]->buffer + (uint32_t)py * r;
			const uint32_t* line = cornerLine[i]->buffer + (uint32_t)py * r;
			for(int px = 0; px < r; px++) {
				uint32_t a = row[px] >> 24;
				if(a == 0)
					continue;
				uint32_t c = row[px];
				if(ri > 0) {
					uint32_t ic = inner[px] >> 24;
					uint32_t bc = a > ic ? a - ic : 0;
					if(bc != 0) {
						uint32_t f = bc * 256 / a;
						if(f > 256) f = 256;
						c = mixc(c, band, (int)f);
					}
					if(!hasTitle) {
						uint32_t lc = line[px] >> 24;
						if(lc != 0) {
							uint32_t f = lc * 256 / a;
							if(f > 256) f = 256;
							c = mixc(c, 0xffc2c2c2, (int)f);
						}
					}
				}
				uint32_t rc = ring[px] >> 24;
				if(rc != 0) {
					uint32_t f = rc * 256 / a;
					if(f > 256) f = 256;
					c = mixc(c, outline, (int)f);
				}
				row[px] = (a << 24) | (c & 0x00ffffff);
			}
		}
	}
}

void MacosxWM::getColor(uint32_t *fg, uint32_t* bg, bool top) {
	*fg = top ? 0xff000000 : AQUA_INACT_TEXT;
	*bg = top ? xwm.theme.frameBGColor : 0xfff2f2f2;
}

void MacosxWM::updateTheme(bool loadFromX) {
	XWM::updateTheme(loadFromX);
}

/*Procedural Aqua blue wallpaper: a deep blue vertical gradient lit by a
  broad glow from the lower left, crossed by two soft flowing light bands
  and one dark counter-band. Rendered once at 512x384 (the display's aspect
  ratio); drawDesktop fit-scales it to the actual screen size.*/
graph_t* MacosxWM::genDesktopPattern(void) {
	const int W = 512, H = 384;
	graph_t* g = graph_new(NULL, W, H);
	if(g == NULL || g->buffer == NULL)
		return g;
	for(int y = 0; y < H; y++) {
		float v = (float)y / (float)(H - 1);
		for(int x = 0; x < W; x++) {
			float u = (float)x / (float)(W - 1);
			/*base: bright aqua at the top settling into deep blue*/
			float r = 58.0f + (30.0f - 58.0f) * v;
			float gg = 116.0f + (74.0f - 116.0f) * v;
			float b = 201.0f + (150.0f - 201.0f) * v;
			/*broad glow rising from the lower left*/
			float gx = u - 0.36f, gy = v - 0.92f;
			float gd = sqrtf(gx*gx + gy*gy) / 0.85f;
			if(gd < 1.0f) {
				float a = (1.0f - gd) * (1.0f - gd) * 0.55f;
				r += (126.0f - r) * a;
				gg += (178.0f - gg) * a;
				b += (238.0f - b) * a;
			}
			/*flowing light swooshes*/
			float c1 = 0.28f + 0.10f * sinf(u * 4.2f + 0.6f);
			float d1 = fabsf(v - c1) / 0.11f;
			if(d1 < 1.0f) {
				float a = (1.0f - d1) * (1.0f - d1) * 0.30f;
				r += (168.0f - r) * a;
				gg += (208.0f - gg) * a;
				b += (246.0f - b) * a;
			}
			float c2 = 0.74f + 0.12f * sinf(u * 3.1f + 2.2f);
			float d2 = fabsf(v - c2) / 0.15f;
			if(d2 < 1.0f) {
				float a = (1.0f - d2) * (1.0f - d2) * 0.22f;
				r += (150.0f - r) * a;
				gg += (196.0f - gg) * a;
				b += (240.0f - b) * a;
			}
			/*dark counter-band keeps the top right from washing out*/
			float c3 = 0.10f + 0.07f * sinf(u * 5.0f + 1.0f);
			float d3 = fabsf(v - c3) / 0.09f;
			if(d3 < 1.0f) {
				float a = (1.0f - d3) * (1.0f - d3) * 0.12f;
				r += (22.0f - r) * a;
				gg += (52.0f - gg) * a;
				b += (112.0f - b) * a;
			}
			int ri = (int)r, gi = (int)gg, bi = (int)b;
			if(ri < 0) ri = 0;
			if(ri > 255) ri = 255;
			if(gi < 0) gi = 0;
			if(gi > 255) gi = 255;
			if(bi < 0) bi = 0;
			if(bi > 255) bi = 255;
			g->buffer[(uint32_t)y * W + x] =
					0xff000000 | ((uint32_t)ri << 16) | ((uint32_t)gi << 8) | (uint32_t)bi;
		}
	}
	return g;
}

/*The base drawDesktop only fit-scales the pattern on the SECOND draw, but a
  static desktop never gets one, leaving the raw 512x384 tile centered on
  screen. Override it: keep the small procedural source and cache a
  screen-sized fit, rebuilt whenever the display size changes (resolution
  switch or theme reload frees desktopPattern).*/
void MacosxWM::drawDesktop(graph_t* g) {
	if(desktopPattern == NULL ||
			desktopPattern->w != g->w || desktopPattern->h != g->h) {
		if(desktopPattern != NULL) {
			graph_free(desktopPattern);
			desktopPattern = NULL;
		}
		if(aquaSrc == NULL)
			aquaSrc = genDesktopPattern();
		if(aquaSrc != NULL && aquaSrc->buffer != NULL) {
			desktopPattern = graph_new_shm(g->w, g->h);
			if(desktopPattern != NULL)
				graph_scale_fit_tof(aquaSrc, desktopPattern);
		}
	}
	if(desktopPattern == NULL || desktopPattern->buffer == NULL) {
		graph_clear(g, xwm.theme.desktopBGColor);
		return;
	}
	graph_blt(desktopPattern, 0, 0, g->w, g->h, g, 0, 0, g->w, g->h);
}

/*Traffic lights, left to right: close, minimize, zoom. Each rect is the
  button's own square, centered vertically in the title band.*/
void MacosxWM::getClose(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int s = tm((int)xwm.theme.titleH, AQUA_BTN_D);
	rect->x = frameW + tm((int)xwm.theme.titleH, AQUA_BTN_X0) - s/2;
	rect->y = frameW + ((int)xwm.theme.titleH - s)/2;
	rect->w = s;
	rect->h = s;
}

void MacosxWM::getMin(xinfo_t* info, grect_t* rect) {
	getClose(info, rect);
	rect->x += tm((int)xwm.theme.titleH, AQUA_BTN_GAP);
}

void MacosxWM::getMax(xinfo_t* info, grect_t* rect) {
	getClose(info, rect);
	rect->x += tm((int)xwm.theme.titleH, AQUA_BTN_GAP) * 2;
}

void MacosxWM::getResize(xinfo_t* info, grect_t* rect) {
	int frameW = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.frameW;
	int shadow = ((info->style & XWIN_STYLE_NO_FRAME) != 0 ||
			info->state == XWIN_STATE_MAX) ? 0 : (int)xwm.theme.shadow;
	int rszW = hs(AQUA_GROW_SIDE);
	rect->x = info->winr.w - rszW - frameW - shadow;
	rect->y = info->winr.h - rszW - frameW - shadow;
	rect->w = rszW + frameW;
	rect->h = rszW + frameW;
}

void MacosxWM::drawDragFrame(graph_t* g, grect_t* r) {
	int wd = hs(1);
	if(wd < 1) wd = 1;
	graph_frame(g, r->x-wd, r->y-wd,
			r->w+wd*2, r->h+wd*2, wd, 0xff8a8a8a, false);
}

/*The grow box: a right-triangle grip flush into the SQUARE bottom-right
  corner - three embossed "/" ridges on the anti-diagonals dx+dy = i*gap,
  growing longer away from the corner, dark stroke with a white highlight
  one row below. Only the bottom-right corner is marked; the mirrored
  bottom-left dispatch is skipped, and an unfocused window hides the grip
  like the reference.*/
void MacosxWM::drawResize(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	if(!top)
		return;
	if(r->x + r->w/2 < info->winr.w/2)
		return;
	int t = hs(1);
	if(t < 1) t = 1;
	int shadow = (int)xwm.theme.shadow;
	int W = info->winr.w - shadow;
	int H = info->winr.h - shadow;
	int m = hs(2);
	int gap = hs(4);
	for(int i = 1; i <= 3; i++) {
		int s = i * gap;
		for(int k = 0; k <= s; k += t) {
			int x = W - m - k, y = H - m - (s - k);
			for(int wy = 0; wy < t; wy++)
				for(int wx = 0; wx < t; wx++)
					putClipped(g, x+wx, y+wy, 0xff808080);
			for(int wx = 0; wx < t; wx++)
				putClipped(g, x+wx, y+t, 0xffffffff);
		}
	}
}

void MacosxWM::drawClose(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	aquaButton(g, r, top ? AQUA_CLOSE : AQUA_INACT_GEL,
			top && xwm.pressed == XWM_PRESS_CLOSE, 0);
}

void MacosxWM::drawMin(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	aquaButton(g, r, top ? AQUA_MIN : AQUA_INACT_GEL,
			top && xwm.pressed == XWM_PRESS_MIN, 1);
}

void MacosxWM::drawMax(graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)info;
	aquaButton(g, r, top ? AQUA_MAX : AQUA_INACT_GEL,
			top && xwm.pressed == XWM_PRESS_MAX, 2);
}

void MacosxWM::drawFrame(graph_t* desktop_g, graph_t* frame_g, graph_t* ws_g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g; (void)ws_g;
	if((info->style & XWIN_STYLE_NO_FRAME) != 0)
		return;
	int fw = (int)xwm.theme.frameW;
	if(fw < 1 || r->w <= fw*2 || r->h <= fw*2)
		return;
	int t = hs(1);
	if(t < 1) t = 1;
	uint32_t outline = top ? 0xff7a7a7a : 0xffa9a9a9;
	uint32_t band = top ? 0xffe9e9e9 : 0xfff2f2f2;

	/*flat light ring*/
	graph_fill_rect(frame_g, r->x, r->y, r->w, fw, band);
	graph_fill_rect(frame_g, r->x, r->y+r->h-fw, r->w, fw, band);
	graph_fill_rect(frame_g, r->x, r->y+fw, fw, r->h-fw*2, band);
	graph_fill_rect(frame_g, r->x+r->w-fw, r->y+fw, fw, r->h-fw*2, band);

	/*bottom strip: light at the workspace edge settling darker outward*/
	for(int i = 0; i < fw; i += t) {
		int v = 0xf5 + (0xd2 - 0xf5) * i / (fw > t ? fw - t : 1);
		graph_fill_rect(frame_g, r->x, r->y+r->h-fw+i, r->w, t, gray(v));
	}

	/*inner definition line along the workspace left/right/bottom; the top
	  inner edge belongs to the title separator, never repainted here (the
	  frame hook runs AFTER draw_title and would overdraw it). A frameless
	  title (dock) keeps the lines running from the frame top.*/
	bool hasTitle = (info->style & XWIN_STYLE_NO_TITLE) == 0;
	int wsTop = r->y + fw + (hasTitle ? (int)xwm.theme.titleH : 0);
	/*the straight inner lines start where the concentric corner arc hands
	  over (y = round), never inside the corner square; NO_TITLE windows have
	  square corners and keep their lines running from the frame top*/
	if(hasTitle && wsTop < r->y + (int)xwm.theme.round)
		wsTop = r->y + (int)xwm.theme.round;
	int ih = r->y + r->h - fw - wsTop;
	if(ih > 0) {
		graph_fill_rect(frame_g, r->x+fw-t, wsTop, t, ih, 0xffc2c2c2);
		graph_fill_rect(frame_g, r->x+r->w-fw, wsTop, t, ih, 0xffc2c2c2);
	}
	graph_fill_rect(frame_g, r->x+fw, r->y+r->h-fw, r->w-fw*2, t, 0xffc8c8c8);

	/*1px outer outline, square corners (the top ones get cut below)*/
	graph_fill_rect(frame_g, r->x, r->y, r->w, t, outline);
	graph_fill_rect(frame_g, r->x, r->y+r->h-t, r->w, t, outline);
	graph_fill_rect(frame_g, r->x, r->y+t, t, r->h-2*t, outline);
	graph_fill_rect(frame_g, r->x+r->w-t, r->y+t, t, r->h-2*t, outline);

	/*rounded TOP corners last: the mask only lowers alpha, so any later
	  stroke would re-raise it; draw_resize/draw_shadow only touch the
	  bottom/right bands and never climb into these corners*/
	cutTopCorners(frame_g, r, top, hasTitle);
}

void MacosxWM::drawTitle(graph_t* desktop_g, graph_t* g, xinfo_t* info, grect_t* r, bool top) {
	(void)desktop_g;
	bool pressed = (xwm.pressed == XWM_PRESS_TITLE);
	int t = hs(1);
	if(t < 1) t = 1;

	/*pinstripes washed by a vertical gradient: focused rows alternate
	  white / #e2e2e2 and darken ~46 steps toward the separator; unfocused
	  rows barely stripe and barely shade, reading as flat light gray*/
	int span = r->h > t ? r->h - t : 1;
	for(int yy = r->y; yy < r->y + r->h; yy += t) {
		int row = (yy - r->y) / t;
		int fade = (yy - r->y) * (top ? 46 : 12) / span;
		int base = top ? ((row & 1) ? 0xe2 : 0xfb) : ((row & 1) ? 0xef : 0xf7);
		uint32_t c = gray(base - fade);
		if(pressed)
			c = shade(c, -18);
		graph_fill_rect(g, r->x, yy, r->w, t, c);
	}
	/*hard separator into the client area*/
	graph_fill_rect(g, r->x, r->y+r->h-t, r->w, t, top ? 0xff8c8c8c : 0xffb4b4b4);

	/*title centered on the whole bar; a symmetric margin keeps it off the
	  traffic lights on the left and mirrors that clearance on the right,
	  so long titles clip evenly instead of running under the buttons*/
	uint32_t fg = top ? 0xff000000 : AQUA_INACT_TEXT;
	int margin = tm(r->h, AQUA_BTN_X0 + 2*AQUA_BTN_GAP + AQUA_BTN_D/2 + 6);
	int avail = r->w - 2*margin;
	if(avail <= 0)
		return;
	grect_t savedClip = g->clip;
	grect_t bounds = {0, 0, g->w, g->h};
	grect_t clip = {r->x + margin, r->y, avail, r->h};
	if(grect_insect(&bounds, &clip)) {
		if(savedClip.w > 0 && savedClip.h > 0)
			grect_insect(&savedClip, &clip);
		g->clip = clip;
	}
	graph_draw_text_font_align(g, r->x + margin, r->y, avail, r->h,
			info->title, font, xwm.theme.fontSize, fg, FONT_ALIGN_CENTER);
	g->clip = savedClip;
}

/*Aqua keeps the BOTTOM corners square, so the stock graph_shadow_round
  (all four corners rounded) leaves notches under the square corners and a
  gray wedge where the rounded shadow meets them. Render the shadow here
  as a distance field around a rounded-top / square-bottom silhouette:
  right and bottom bands only (light comes from the top-left), quadratic
  falloff out to the band edge, same soft strength as the stock shadow.
  The top-right corner square samples the quarter-circle so the shadow
  shows through the cut corner arc exactly like the frame mask, and the
  band fades in from the top edge so the corner reads tucked under the
  window. The bottom-left end wraps a quarter-circle tuck instead of
  stopping in a hard vertical edge, giving the same recessed 3D corner.*/
void MacosxWM::drawShadow(graph_t* desktop_g, graph_t* g, xinfo_t* info, bool top) {
	(void)desktop_g; (void)top;
	if((info->style & XWIN_STYLE_NO_FRAME) != 0 || info->state == XWIN_STATE_MAX)
		return;
	int shadow = (int)xwm.theme.shadow;
	if(shadow <= 0)
		return;
	int w = (int)info->winr.w, h = (int)info->winr.h;
	int fw = w - shadow, fh = h - shadow;
	if(fw <= 0 || fh <= 0)
		return;
	/*NO_TITLE windows are square everywhere: no arc wrap at the top-right*/
	int r = ((info->style & XWIN_STYLE_NO_TITLE) == 0) ? (int)xwm.theme.round : 0;
	if(r < 0) r = 0;
	if(r > fw/2) r = fw/2;
	if(r > fh/2) r = fh/2;
	const uint32_t A = 0x60;
	float inv = 1.0f / (float)shadow;
	float cx = (float)(fw - r), cy = (float)r;
	float tuck = (float)(r + shadow);
	float rs = tuck; /*bottom-left wrap radius*/

	/*right band, reaching into the rounded top-right corner square*/
	int x0 = fw - r;
	if(x0 < 0) x0 = 0;
	for(int y = 0; y < fh; y++) {
		float py = (float)y + 0.5f;
		for(int x = x0; x < w; x++) {
			float px = (float)x + 0.5f;
			float d;
			if(r > 0 && y < r && x > fw - r) {
				float dx = px - cx, dy = py - cy;
				d = sqrtf(dx*dx + dy*dy) - (float)r;
			}
			else {
				float dx = px - (float)fw; if(dx < 0) dx = 0;
				float dy = py - (float)fh; if(dy < 0) dy = 0;
				d = sqrtf(dx*dx + dy*dy);
			}
			if(d <= 0.0f || d >= (float)shadow)
				continue;
			float t = 1.0f - d * inv;
			/*tuck the band in from the top edge: no shadow hard-stops at
			  the top-right corner, it fades in like a recessed corner*/
			float ft = py / tuck;
			if(ft > 1.0f) ft = 1.0f;
			uint32_t a = (uint32_t)((float)A * t * t * ft);
			if(a != 0)
				graph_pixel(g, x, y, a << 24);
		}
	}
	/*bottom band: square wrap at the right end, quarter-circle tuck at the
	  left end so the shadow curves away under the corner instead of
	  cutting off in a hard vertical edge*/
	for(int y = fh; y < h; y++) {
		float py = (float)y + 0.5f;
		float dy = py - (float)fh;
		for(int x = 0; x < w; x++) {
			float px = (float)x + 0.5f;
			float d;
			if(px < rs) {
				float dx = px - rs, dy2 = py - ((float)fh - rs);
				d = sqrtf(dx*dx + dy2*dy2) - rs;
			}
			else {
				float dx = px - (float)fw; if(dx < 0) dx = 0;
				d = sqrtf(dx*dx + dy*dy);
			}
			if(d <= 0.0f || d >= (float)shadow)
				continue;
			float t = 1.0f - d * inv;
			uint32_t a = (uint32_t)((float)A * t * t);
			if(a != 0)
				graph_pixel(g, x, y, a << 24);
		}
	}
}

MacosxWM::~MacosxWM(void) {
	for(int i = 0; i < 2; i++) {
		if(cornerMask[i] != NULL) graph_free(cornerMask[i]);
		if(cornerRing[i] != NULL) graph_free(cornerRing[i]);
		if(cornerInner[i] != NULL) graph_free(cornerInner[i]);
		if(cornerLine[i] != NULL) graph_free(cornerLine[i]);
	}
	if(aquaSrc != NULL) graph_free(aquaSrc);
}

MacosxWM::MacosxWM(void) {
	cornerMask[0] = cornerMask[1] = NULL;
	cornerRing[0] = cornerRing[1] = NULL;
	cornerInner[0] = cornerInner[1] = NULL;
	cornerLine[0] = cornerLine[1] = NULL;
	cornerMaskSize = 0;
	cornerMaskFw = 0;
	aquaSrc = NULL;
	xwm.theme.desktopBGColor = 0xff2f62b8;
	xwm.theme.desktopFGColor = 0xff7fb2f0;
	xwm.theme.frameBGColor = 0xffe9e9e9;
	xwm.theme.frameFGColor = 0xff000000;
	xwm.theme.frameW = AQUA_FRAME_W;
	xwm.theme.titleH = AQUA_TITLE_H;
	xwm.theme.shadow = AQUA_SHADOW;
	xwm.theme.round = AQUA_ROUND;
	xwm.theme.bgEffect = BG_EFFECT_NONE;
	/*frameAlpha keeps the client pixels in frame_g so the grow box can sit
	  over the content corner and the corner masks can cut the title arcs;
	  the compositor blends the four corner squares from frame_g, and the
	  square bottom corners stay opaque there*/
	xwm.theme.frameAlpha = true;
}