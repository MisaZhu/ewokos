#include "SetupUI.h"
#include <Widget/Label.h>
#include <graph/graph_ex.h>
#include <graph/graph_image.h>
#include <x++/X.h>
#include <font/font.h>
#include <math.h>
#include <dirent.h>
#include <string.h>
#include <algorithm>
#include <mouse/mouse.h>
#include <ewoksys/vdevice.h>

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

void drawEthGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/10 > lw)
		lw = size/10;
	int32_t ww = size*84/100;
	int32_t wh = size*64/100;
	int32_t wx = cx - ww/2;
	int32_t wy = cy - wh/2;
	graph_round(g, wx, wy, ww, wh, X::hidpiSize(2), lw, color);
	/* contact pins inside the jack */
	int32_t py0 = wy + wh*24/100;
	int32_t py1 = wy + wh*56/100;
	for(int i=0; i<4; i++) {
		int32_t px = wx + ww*(22 + i*19)/100;
		graph_wline(g, px, py0, px, py1, lw, color);
	}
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

void drawDisplayGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/10 > lw)
		lw = size/10;
	int32_t ww = size*88/100;
	int32_t wh = size*58/100;
	int32_t wx = cx - ww/2;
	int32_t wy = cy - wh/2 - size*10/100;
	graph_round(g, wx, wy, ww, wh, X::hidpiSize(2), lw, color);
	graph_wline(g, cx, wy+wh, cx, wy+wh+size*12/100, lw, color);
	graph_wline(g, cx-ww*26/100, wy+wh+size*12/100,
			cx+ww*26/100, wy+wh+size*12/100, lw, color);
}

static const uint32_t badgeHues[ICON_COUNT] = {
	0xff0a84ff, /* wifi: system blue */
	0xff30b0c7, /* ethernet: system teal */
	0xff5e5ce6, /* bluetooth: indigo */
	0xffbf5af2, /* appearance: purple */
	0xffffd60a, /* display: system yellow */
	0xff8e8e93, /* window manager: gray */
	0xff30d158, /* terminal: green */
	0xff64d2ff, /* x server: cyan */
	0xffff9f0a  /* launcher: orange */
};

void drawIconBadge(graph_t* g, int32_t x, int32_t y, int32_t size, int kind) {
	if(kind < 0 || kind >= ICON_COUNT)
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
	case ICON_ETHERNET:
		drawEthGlyph(g, cx, cy, gs, white);
		break;
	case ICON_BT:
		drawBtGlyph(g, cx, cy, gs, white);
		break;
	case ICON_DISPLAY:
		drawDisplayGlyph(g, cx, cy, gs, white);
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
	case ICON_LAUNCHER: {
		/* dock grid: four mini app tiles */
		int32_t ts = gs*38/100;
		int32_t gap = gs*12/100;
		int32_t ox = cx - ts - gap/2;
		int32_t oy = cy - ts - gap/2;
		int32_t r = X::hidpiSize(2);
		if(r > ts/3)
			r = ts/3;
		for(int ty=0; ty<2; ty++)
			for(int tx=0; tx<2; tx++)
				graph_fill_round(g, ox + tx*(ts+gap), oy + ty*(ts+gap),
						ts, ts, r, white);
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

Pane::Pane(const std::string& t): title(t), active(false),
		scrollY(0), contentH(0), dragging(false),
		sbDragging(false), sbGrabOff(0) {
	setType(Container::FIXED);
}

void Pane::clampScroll() {
	int32_t m = maxScroll();
	if(scrollY > m)
		scrollY = m;
	if(scrollY < 0)
		scrollY = 0;
}

void Pane::scrollTo(int32_t y) {
	int32_t old = scrollY;
	scrollY = y;
	clampScroll();
	if(scrollY != old) {
		layout();
		update();
	}
}

void Pane::scrollBy(int32_t dy) {
	if(maxScroll() <= 0 || dy == 0)
		return;
	scrollTo(scrollY + dy);
}

grect_t Pane::viewRect(const grect_t& r) {
	grect_t v = {r.x, r.y + viewTop(), r.w, viewH()};
	return v;
}

void Pane::clipView(graph_t* g, const grect_t& r) {
	grect_t v = viewRect(r);
	if(g->clip.w > 0 && g->clip.h > 0) {
		if(!grect_insect(&g->clip, &v)) {
			/*view and incoming clip don't overlap (restoring the surface
			  under a child outside the scroll view): libgraph reads a
			  zero-size clip as "no clip", which would let the view draws
			  wipe the whole pane. Park a positive-size clip outside the
			  canvas so every primitive culls to nothing.*/
			g->clip.x = g->w + 1;
			g->clip.y = g->h + 1;
			g->clip.w = 1;
			g->clip.h = 1;
			return;
		}
	}
	graph_set_clip(g, v.x, v.y, v.w, v.h);
}

void Pane::placeChild(Widget* wd, int32_t x, int32_t y, int32_t w, int32_t h) {
	int32_t ry = y - scrollY;
	int32_t top = viewTop();
	int32_t bot = top + viewH();
	int32_t vy = ry > top ? ry : top;
	int32_t vb = (ry + h) < bot ? (ry + h) : bot;
	if(vb <= vy) {
		wd->hide();
		return;
	}
	wd->show();
	/*widget painting is clipped to its own rect, so shrinking the area
	  to the visible slice is what keeps scrolled children inside the view*/
	wd->setArea(x, vy, w, vb - vy);
}

bool Pane::onEvent(xevent_t* ev) {
	if(!visible || disabled)
		return false;
	if(ev->type == XEVT_MOUSE && maxScroll() > 0) {
		gpos_t ip = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		bool inView = ip.x >= 0 && ip.x < area.w &&
				ip.y >= viewTop() && ip.y < viewTop() + viewH();
		/*wheel notches arrive as MOVE events with a scroll button.
		  Natural scrolling: the content follows the wheel like touch,
		  so an UP notch moves the view down the document*/
		if(ev->state == MOUSE_STATE_MOVE &&
				(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ||
				 ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN)) {
			if(inView) {
				int32_t step = X::hidpiSize(40);
				scrollBy(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ?
						step : -step);
				return true;
			}
			return false;
		}
		/*scrollbar: grab the thumb (or jump to a track press) and drag*/
		grect_t thumb = scrollThumbRect();
		int32_t tol = X::hidpiSize(4);
		bool inSb = ip.x >= sbX() - tol && ip.x < sbX() + sbW() + tol &&
				ip.y >= viewTop() && ip.y < viewTop() + viewH();
		if(ev->state == MOUSE_STATE_DOWN && inSb) {
			if(ip.y >= thumb.y && ip.y < thumb.y + thumb.h)
				sbGrabOff = ip.y - thumb.y;
			else {
				sbGrabOff = thumb.h/2;
				int32_t travel = viewH() - thumb.h;
				if(travel > 0)
					scrollTo((ip.y - sbGrabOff - viewTop()) * maxScroll() /
							travel);
			}
			sbDragging = true;
			return true;
		}
		if(sbDragging && (ev->state == MOUSE_STATE_DRAG ||
				ev->state == MOUSE_STATE_MOVE)) {
			int32_t travel = viewH() - thumb.h;
			if(travel > 0)
				scrollTo((ip.y - sbGrabOff - viewTop()) * maxScroll() / travel);
			return true;
		}
		/*clear the drag latch before child dispatch: a child that consumes
		  the UP (button click, dialog popup) must not swallow the release
		  that ends a drag-scroll, or plain moves keep scrolling forever*/
		if(ev->state == MOUSE_STATE_UP) {
			dragging = false;
			sbDragging = false;
		}
		if(Container::onEvent(ev))
			return true;
		/*press on empty content + move = 1:1 drag scroll*/
		if(ev->state == MOUSE_STATE_DOWN && inView) {
			dragging = true;
			dragLast = ip;
			return true;
		}
		if(dragging && (ev->state == MOUSE_STATE_DRAG ||
				ev->state == MOUSE_STATE_MOVE)) {
			scrollBy(dragLast.y - ip.y);
			dragLast = ip;
			return true;
		}
		return false;
	}
	return Container::onEvent(ev);
}

grect_t Pane::scrollThumbRect() {
	int32_t vh = viewH();
	int32_t ch = contentH > vh ? contentH : vh;
	int32_t th = (int32_t)((int64_t)vh * vh / ch);
	if(th < X::hidpiSize(24))
		th = X::hidpiSize(24);
	if(th > vh)
		th = vh;
	int32_t travel = vh - th;
	int32_t ty = viewTop();
	if(maxScroll() > 0 && travel > 0)
		ty += travel * scrollY / maxScroll();
	grect_t t = {sbX(), ty, sbW(), th};
	return t;
}

void Pane::drawScrollBar(graph_t* g, XTheme* theme, const grect_t& r) {
	if(maxScroll() <= 0)
		return;
	graph_fill_round(g, r.x + sbX(), r.y + viewTop(), sbW(), viewH(),
			sbW()/2, hairline(theme));
	grect_t t = scrollThumbRect();
	graph_fill_round(g, r.x + t.x, r.y + t.y, t.w, t.h, t.w/2,
			mixColor(ink(theme), contentBG(theme), 45));
}

void Pane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, contentBG(theme));
	graph_draw_text_font(g, r.x + pad(), r.y + X::hidpiSize(12),
			title.c_str(), theme->getFont(),
			theme->basic.fontSize + X::hidpiSize(8), ink(theme));
}

int32_t Pane::hintLineH(XTheme* theme) const {
	uint32_t tw, th;
	font_text_size("Ag", theme->getFont(), theme->basic.fontSize, &tw, &th);
	return (int32_t)th;
}

/*greedy word wrap; a single word wider than avail is split by chars so
  long paths never overflow the line*/
void Pane::wrapText(XTheme* theme, int32_t avail, const char* text,
		std::vector<std::string>& lines) const {
	lines.clear();
	if(text == NULL || text[0] == 0 || avail <= 0)
		return;
	font_t* font = theme->getFont();
	uint32_t fs = theme->basic.fontSize;
	std::string src = text;
	std::string line;
	size_t i = 0;
	while(i < src.size()) {
		size_t sp = src.find(' ', i);
		std::string word = src.substr(i, sp == std::string::npos ?
				std::string::npos : sp - i);
		i = (sp == std::string::npos) ? src.size() : sp + 1;
		std::string cand = line.empty() ? word : line + " " + word;
		uint32_t tw, th;
		font_text_size(cand.c_str(), font, fs, &tw, &th);
		if((int32_t)tw <= avail) {
			line = cand;
			continue;
		}
		if(!line.empty()) {
			lines.push_back(line);
			line.clear();
		}
		/*word alone still too wide: hard-split it*/
		font_text_size(word.c_str(), font, fs, &tw, &th);
		if((int32_t)tw > avail) {
			std::string piece;
			for(size_t c = 0; c < word.size(); c++) {
				std::string cand2 = piece + word[c];
				font_text_size(cand2.c_str(), font, fs, &tw, &th);
				if((int32_t)tw > avail && !piece.empty()) {
					lines.push_back(piece);
					piece.clear();
				}
				piece += word[c];
			}
			line = piece;
		}
		else
			line = word;
	}
	if(!line.empty())
		lines.push_back(line);
}

int32_t Pane::applyBandH(XTheme* theme, int32_t w) const {
	/*Apply button + bottom pad*/
	int32_t band = X::hidpiSize(52);
	if(theme != NULL && !hint.empty()) {
		std::vector<std::string> lines;
		wrapText(theme, w - 2*pad(), hint.c_str(), lines);
		if(!lines.empty())
			band += X::hidpiSize(8) + (int32_t)lines.size()*hintLineH(theme);
	}
	return band;
}

int32_t Pane::applyBandH() {
	WidgetWin* win = getWin();
	XTheme* theme = win != NULL ? win->getTheme() : NULL;
	if(theme == NULL)
		return X::hidpiSize(78);
	return applyBandH(theme, area.w);
}

void Pane::drawApplyHint(graph_t* g, XTheme* theme, const grect_t& r,
		const grect_t& apply, const char* text) {
	std::vector<std::string> lines;
	wrapText(theme, r.w - 2*pad(), text, lines);
	int32_t lh = hintLineH(theme);
	int32_t y = apply.y - X::hidpiSize(8) - (int32_t)lines.size()*lh;
	for(uint32_t i = 0; i < lines.size(); i++)
		graph_draw_text_font(g, r.x + pad(), y + (int32_t)i*lh,
				lines[i].c_str(), theme->getFont(),
				theme->basic.fontSize, subText(theme));
}

/* ---------------- content-surface push button ---------------- */

void PaneButton::paintPanel(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), cardBG(theme));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), 1, hairline(theme));
}

void PaneButton::drawLabel(graph_t* g, XTheme* theme, const grect_t& r,
		uint32_t color) {
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	const char* text = label.c_str();
	int32_t pad = X::hidpiSize(8);
	int32_t avail = r.w - 2*pad;
	if(tailToFit && avail > 0) {
		uint32_t tw, th;
		font_text_size(text, font, theme->basic.fontSize, &tw, &th);
		if((int32_t)tw > avail) {
			/*long path: drop leading characters until the tail fits,
			  then right-align it so the text end sits at the right edge*/
			const char* tail = text;
			while(*tail != 0) {
				font_text_size(tail, font, theme->basic.fontSize, &tw, &th);
				if((int32_t)tw <= avail)
					break;
				tail++;
			}
			graph_draw_text_font_align(g, r.x + pad, r.y, avail, r.h,
					tail, font, theme->basic.fontSize, color,
					FONT_ALIGN_RIGHT | FONT_ALIGN_V_CENTER);
			return;
		}
	}
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			text, font, theme->basic.fontSize, color, FONT_ALIGN_CENTER);
}

void PaneButton::paintUp(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
	drawLabel(g, theme, r, ink(theme));
}

void PaneButton::paintDown(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6),
			mixColor(ink(theme), cardBG(theme), 10));
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), 1, hairline(theme));
	drawLabel(g, theme, r, ink(theme));
}

void PaneButton::paintDisabled(graph_t* g, XTheme* theme, const grect_t& r) {
	paintPanel(g, theme, r);
	drawLabel(g, theme, r, dimText(theme));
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

void RoundSlider::onResize() {
	Slider::onResize(); /*apply a value loaded before the first layout*/
	uint32_t max = area.w > area.h ? (uint32_t)(area.w - area.h) : 0;
	if(max > 0) {
		/*the travel changed (window resize or scroll-fold clipping):
		  re-map the knob from the authoritative logical value so the
		  knob scales with the track while the value stays put*/
		setValue(getValue());
	}
}

/* ---------------- wallpaper preview ---------------- */

WallPreview::WallPreview(): image(NULL) { }

WallPreview::~WallPreview() {
	if(image != NULL)
		graph_free(image);
}

bool WallPreview::loadImage(const char* fname) {
	if(image != NULL)
		graph_free(image);
	image = graph_image_new(X::getResFullName(fname).c_str());
	if(image == NULL)
		return false;
	update();
	return true;
}

void WallPreview::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
	if(image == NULL || image->w <= 0 || image->h <= 0)
		return;

	/*per axis: bigger than the view -> center-crop (Image behavior);
	  smaller -> repeat, anchored so one copy sits exactly centered*/
	int32_t ix = 0, iw = image->w;
	if(iw > r.w) {
		ix = (iw - r.w)/2;
		iw = r.w;
	}
	int32_t iy = 0, ih = image->h;
	if(ih > r.h) {
		iy = (ih - r.h)/2;
		ih = r.h;
	}

	int32_t x0 = r.x + (r.w - iw)/2;
	while(x0 > r.x)
		x0 -= iw;
	int32_t y0 = r.y + (r.h - ih)/2;
	while(y0 > r.y)
		y0 -= ih;
	/*the widget clip is r, so edge tiles are cut by the blit clip*/
	for(int32_t y = y0; y < r.y + r.h; y += ih) {
		for(int32_t x = x0; x < r.x + r.w; x += iw) {
			graph_blt_alpha(image, ix, iy, iw, ih,
					g, x, y, iw, ih, 0xff);
		}
	}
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

void setupListChoices(const char* path, bool wantDirs,
		std::vector<std::string>& out) {
	out.clear();
	DIR* d = opendir(path);
	if(d == NULL)
		return;
	struct dirent* it;
	while((it = readdir(d)) != NULL) {
		if(it->d_name[0] == '.')
			continue;
		/*deploy backups (<name>.old) are not selectable choices*/
		size_t n = strlen(it->d_name);
		if(n > 4 && strcmp(it->d_name + n - 4, ".old") == 0)
			continue;
		if(wantDirs && it->d_type != DT_DIR)
			continue;
		if(!wantDirs && it->d_type == DT_DIR)
			continue;
		out.push_back(it->d_name);
	}
	closedir(d);
	std::sort(out.begin(), out.end());
}

bool setupLoadConf(x_conf_info_t* conf) {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return false;
	proto_t out;
	PF->init(&out);
	if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_CONF, NULL, &out) != 0) {
		PF->clear(&out);
		return false;
	}
	/*validity marker: an old server's empty reply reads 0 here*/
	if(proto_read_int(&out) != 1) {
		PF->clear(&out);
		return false;
	}
	proto_read_to(&out, conf, sizeof(x_conf_info_t));
	PF->clear(&out);
	return true;
}

int setupSaveConf(const x_conf_info_t* conf) {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return -1;
	proto_t in, out;
	PF->init(&in)->add(&in, conf, sizeof(x_conf_info_t));
	PF->init(&out);
	int res = dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_CONF, &in, &out);
	int rc = res == 0 ? proto_read_int(&out) : -1;
	PF->clear(&in);
	PF->clear(&out);
	return rc;
}

}