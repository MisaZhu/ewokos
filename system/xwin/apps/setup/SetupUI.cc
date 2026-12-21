#include "SetupUI.h"
#include <Widget/Label.h>
#include <graph/graph_ex.h>
#include <font/font.h>
#include <math.h>

namespace Ewok {

uint32_t mixColor(uint32_t a, uint32_t b, int pct) {
	if(pct < 0) pct = 0;
	if(pct > 100) pct = 100;
	uint32_t r = (color_r(a)*pct + color_r(b)*(100-pct)) / 100;
	uint32_t g = (color_g(a)*pct + color_g(b)*(100-pct)) / 100;
	uint32_t bl = (color_b(a)*pct + color_b(b)*(100-pct)) / 100;
	return argb(0xff, r, g, bl);
}

uint32_t cardBG(XTheme* t) {
	uint32_t bg = t->basic.docBGColor;
	int lum = (color_r(bg)*299 + color_g(bg)*587 + color_b(bg)*114) / 1000;
	/* cards read as elevated paper: near-white on light content, a lifted
	   gray on dark content; both stay a clear step above the field */
	int pct = (lum < 128) ? 9 : 62;
	return mixColor(0xffffffff, bg, pct);
}

/* ---------------- glyphs ---------------- */

void drawWifiGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/9 > lw)
		lw = size/9;
	int32_t dy = cy + size*32/100;
	graph_fill_circle(g, cx, dy, size*9/100 + 1, color);
	graph_arc(g, cx, dy, size*26/100, lw, 45, 135, color);
	graph_arc(g, cx, dy, size*44/100, lw, 45, 135, color);
	graph_arc(g, cx, dy, size*62/100, lw, 45, 135, color);
}

void drawBtGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/10 > lw)
		lw = size/10;
	int32_t h = size*42/100;
	int32_t w = size*26/100;
	graph_wline(g, cx, cy-h, cx, cy+h, lw, color);
	graph_wline(g, cx, cy-h, cx+w, cy-h/2, lw, color);
	graph_wline(g, cx+w, cy-h/2, cx-w, cy+h/2, lw, color);
	graph_wline(g, cx, cy+h, cx+w, cy+h/2, lw, color);
	graph_wline(g, cx+w, cy+h/2, cx-w, cy-h/2, lw, color);
}

void drawCheckGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/7 > lw)
		lw = size/7;
	graph_wline(g, cx-size*35/100, cy, cx-size*8/100, cy+size*26/100, lw, color);
	graph_wline(g, cx-size*8/100, cy+size*26/100, cx+size*38/100, cy-size*28/100, lw, color);
}

void drawLockGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/9 > lw)
		lw = size/9;
	int32_t bw = size*60/100;
	int32_t bh = size*44/100;
	int32_t bx = cx - bw/2;
	int32_t by = cy - bh/2 + size*10/100;
	graph_arc(g, cx, by, size*22/100, lw, 0, 180, color);
	graph_fill_round(g, bx, by, bw, bh, X::hidpiSize(2), color);
}

void drawKeyGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/9 > lw)
		lw = size/9;
	int32_t r = size*18/100;
	graph_circle(g, cx-size*16/100, cy, r, lw, color);
	graph_wline(g, cx-size*16/100+r, cy, cx+size*38/100, cy, lw, color);
	graph_wline(g, cx+size*38/100, cy, cx+size*38/100, cy+size*18/100, lw, color);
	graph_wline(g, cx+size*16/100, cy, cx+size*16/100, cy+size*14/100, lw, color);
}

void drawGearGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/8 > lw)
		lw = size/8;
	int32_t r = size*30/100;
	graph_circle(g, cx, cy, r, lw, color);
	for(int i=0; i<8; i++) {
		float a = (float)(i*45) * 3.14159265f / 180.0f;
		int32_t x1 = cx + (int32_t)(cosf(a)*r);
		int32_t y1 = cy - (int32_t)(sinf(a)*r);
		int32_t x2 = cx + (int32_t)(cosf(a)*size*46/100);
		int32_t y2 = cy - (int32_t)(sinf(a)*size*46/100);
		graph_wline(g, x1, y1, x2, y2, lw, color);
	}
}

static const uint32_t badgeHues[6] = {
	0xff0a84ff, /* wifi: system blue */
	0xff5e5ce6, /* bluetooth: indigo */
	0xffbf5af2, /* appearance: purple */
	0xff8e8e93, /* window manager: gray */
	0xff30d158, /* terminal: green */
	0xff64d2ff  /* x server: cyan */
};

void drawIconBadge(graph_t* g, int32_t x, int32_t y, int32_t size, int kind) {
	if(kind < 0 || kind > 5)
		kind = 0;
	uint32_t hue = badgeHues[kind];
	graph_fill_round(g, x, y, size, size, size*28/100, hue);
	/* subtle top highlight so the badge reads as a glossy tile */
	graph_semi_fill_round(g, x, y, size, size*28/100,
			argb(0x22, 0xff, 0xff, 0xff), true);
	int32_t cx = x + size/2;
	int32_t cy = y + size/2;
	int32_t gs = size*62/100;
	uint32_t white = 0xffffffff;
	switch(kind) {
	case ICON_WIFI:
		drawWifiGlyph(g, cx, cy, gs, white);
		break;
	case ICON_BT:
		drawBtGlyph(g, cx, cy, gs, white);
		break;
	case ICON_APPEARANCE: {
		/* color wheel: six pie slices with a badge-colored hub */
		static const uint32_t wheel[6] = {
			0xffff453a, 0xffff9f0a, 0xffffd60a,
			0xff30d158, 0xff64d2ff, 0xffbf5af2
		};
		int32_t r = gs*46/100;
		for(int i=0; i<6; i++)
			graph_fill_arc(g, cx, cy, r, (float)(i*60-90), (float)((i+1)*60-90), wheel[i]);
		graph_fill_circle(g, cx, cy, r*38/100, hue);
		break;
	}
	case ICON_WM: {
		/* tiny window: rounded outline + title bar line */
		int32_t lw = X::hidpiSize(1);
		if(gs/10 > lw)
			lw = gs/10;
		int32_t ww = gs*84/100;
		int32_t wh = gs*66/100;
		int32_t wx = cx - ww/2;
		int32_t wy = cy - wh/2;
		graph_round(g, wx, wy, ww, wh, X::hidpiSize(2), lw, white);
		graph_wline(g, wx, wy+wh*26/100, wx+ww, wy+wh*26/100, lw, white);
		graph_fill_circle(g, wx+ww*16/100, wy+wh*13/100, lw, white);
		break;
	}
	case ICON_TERM: {
		/* tiny terminal: rounded outline + prompt chevron + cursor bar */
		int32_t lw = X::hidpiSize(1);
		if(gs/10 > lw)
			lw = gs/10;
		int32_t ww = gs*84/100;
		int32_t wh = gs*66/100;
		int32_t wx = cx - ww/2;
		int32_t wy = cy - wh/2;
		graph_round(g, wx, wy, ww, wh, X::hidpiSize(2), lw, white);
		int32_t px = wx + ww*20/100;
		graph_wline(g, px, cy-wh*16/100, px+ww*18/100, cy, lw, white);
		graph_wline(g, px+ww*18/100, cy, px, cy+wh*16/100, lw, white);
		graph_wline(g, wx+ww*52/100, cy+wh*16/100,
				wx+ww*76/100, cy+wh*16/100, lw, white);
		break;
	}
	case ICON_X: {
		/* the X letter: two crossing diagonals */
		int32_t lw = X::hidpiSize(1);
		if(gs/8 > lw)
			lw = gs/8;
		int32_t hs = gs*36/100;
		graph_wline(g, cx-hs, cy-hs, cx+hs, cy+hs, lw, white);
		graph_wline(g, cx+hs, cy-hs, cx-hs, cy+hs, lw, white);
		break;
	}
	}
}

void drawSignalBars(graph_t* g, int32_t rightX, int32_t baseY, int32_t level,
		uint32_t fg, uint32_t dim) {
	const int32_t barW = X::hidpiSize(3);
	const int32_t gap = X::hidpiSize(2);
	const int32_t step = X::hidpiSize(3);
	int32_t totalW = 4*barW + 3*gap;
	int32_t left = rightX - totalW;
	for(int32_t i=0; i<4; i++) {
		int32_t bh = (i+1)*step + X::hidpiSize(1);
		graph_fill_rect(g, left + i*(barW+gap), baseY-bh, barW, bh,
				(i < level) ? fg : dim);
	}
}

int32_t rssiBars(int32_t rssi) {
	if(rssi >= 0)
		return 0;
	if(rssi >= -50)
		return 4;
	if(rssi >= -60)
		return 3;
	if(rssi >= -70)
		return 2;
	return 1;
}

/* ---------------- cards & sections ---------------- */

void drawCard(graph_t* g, const grect_t& r, XTheme* theme) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(8), cardBG(theme));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(8), 1, hairline(theme));
}

void drawSectionTitle(graph_t* g, int32_t x, int32_t y, const char* text, XTheme* theme) {
	graph_draw_text_font(g, x, y, text, theme->getFont(),
			theme->basic.fontSize, subText(theme));
}

void drawRowSep(graph_t* g, int32_t x, int32_t y, int32_t w, XTheme* theme) {
	graph_line(g, x, y, x+w, y, hairline(theme));
}

/* ---------------- pane base ---------------- */

Pane::Pane(const std::string& t): title(t), active(false) {
	setType(Container::FIXED);
}

void Pane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, contentBG(theme));
	graph_draw_text_font(g, r.x + pad(), r.y + X::hidpiSize(12),
			title.c_str(), theme->getFont(),
			theme->basic.fontSize + X::hidpiSize(8), ink(theme));
}

void Pane::drawApplyHint(graph_t* g, XTheme* theme, const grect_t& r,
		const grect_t& apply, const char* text) {
	int32_t fs = (int32_t)theme->basic.fontSize;
	graph_draw_text_font(g, r.x + pad(), apply.y - fs - X::hidpiSize(8),
			text, theme->getFont(), fs, subText(theme));
}

/* ---------------- content-surface push button ---------------- */

void PaneButton::paintPanel(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), cardBG(theme));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), 1, hairline(theme));
}

void PaneButton::paintUp(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, ink(theme), FONT_ALIGN_CENTER);
}

void PaneButton::paintDown(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6),
			mixColor(ink(theme), cardBG(theme), 10));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), 1, hairline(theme));
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, ink(theme), FONT_ALIGN_CENTER);
}

void PaneButton::paintDisabled(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, dimText(theme), FONT_ALIGN_CENTER);
}

/* ---------------- color swatch ---------------- */

ColorSwatch::ColorSwatch() {
	color = 0xff000000;
}

void ColorSwatch::setColor(uint32_t c) {
	color = c;
	update();
}

void ColorSwatch::paintPanel(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(5), color);
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(5), 1, hairline(theme));
}

/* flat chip, no RoundButton bevel: the stock 3D ring shades the window
   bgColor, a lavender halo around the chip on the document-family card.
   The card under the corners outside the chip is restored by the
   container repaint, so nothing here paints the surface. */
void ColorSwatch::paintUp(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
}

void ColorSwatch::paintDown(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(5),
			mixColor(ink(theme), color, 12));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(5), 1, hairline(theme));
}

void ColorSwatch::paintDisabled(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
}

/* ---------------- round slider ---------------- */

RoundSlider::RoundSlider(Widget* owner): Slider(true), owner(owner) {
}

void RoundSlider::drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
	int32_t th = X::hidpiSize(4);
	int32_t ty = r.y + r.h/2 - th/2;
	graph_fill_round(g, r.x, ty, r.w, th, th/2, hairline(theme));
	/* accent fill up to the knob center */
	int32_t fill = (int32_t)getPos() + r.h/2;
	if(fill > th/2)
		graph_fill_round(g, r.x, ty, fill, th, th/2, theme->basic.selectBGColor);
}

void RoundSlider::drawPos(graph_t* g, XTheme* theme, const grect_t& r) {
	int32_t cx = r.x + r.w/2;
	int32_t cy = r.y + r.h/2;
	int32_t rad = r.h/2;
	graph_fill_circle(g, cx, cy, rad, 0xffffffff);
	graph_circle(g, cx, cy, rad, 1, hairline(theme));
}

void RoundSlider::onPosChange() {
	if(owner != NULL)
		owner->update();
}

}