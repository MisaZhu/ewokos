#ifndef WIDGET_CONTROL_UTIL_HH
#define WIDGET_CONTROL_UTIL_HH

/* Shared drawing helpers for the higher-level Widget++ controls. */
#include <Widget/Style.h>
#include <Widget/Widget.h>
#include <x++/XTheme.h>

namespace Ewok {
namespace ControlUtil {

inline int positive(int v) { return v > 0 ? v : 0; }

inline int border(const Style* s) {
	return (s != NULL && s->borderWidth > 0) ? s->borderWidth : 0;
}

inline int insetLeft(const Style* s) {
	return (s != NULL ? positive(s->paddingLeft) : 0) + border(s);
}

inline int insetRight(const Style* s) {
	return (s != NULL ? positive(s->paddingRight) : 0) + border(s);
}

inline int insetTop(const Style* s) {
	return (s != NULL ? positive(s->paddingTop) : 0) + border(s);
}

inline int insetBottom(const Style* s) {
	return (s != NULL ? positive(s->paddingBottom) : 0) + border(s);
}

inline int fontSize(const Style* s, XTheme* theme) {
	if(s != NULL && s->fontSize > 0)
		return s->fontSize;
	return theme != NULL ? (int)theme->basic.fontSize : 12;
}

inline uint32_t withOpacity(uint32_t c, int percent) {
	if(percent < 0 || percent >= 100)
		return c;
	return (c & 0xffffffu) | ((((c >> 24) * percent + 50) / 100) << 24);
}

inline uint32_t textColor(const Style* s, XTheme* theme, bool disabled = false) {
	uint32_t c = (s != NULL && s->hasColor) ? s->color :
		(disabled && theme != NULL ? theme->basic.fgDisableColor :
		 (theme != NULL ? theme->basic.fgColor : 0xff000000));
	int opacity = (s != NULL && s->opacity >= 0) ? s->opacity : 100;
	return withOpacity(c, opacity);
}

inline void drawText(graph_t* g, XTheme* theme, const grect_t& area,
		const char* text, const Style* s, int align, bool disabled = false) {
	if(g == NULL || theme == NULL || text == NULL)
		return;
	font_t* font = theme->getFont();
	if(font == NULL || area.w <= 0 || area.h <= 0)
		return;
	graph_draw_text_font_align(g, area.x, area.y, area.w, area.h, text, font,
			fontSize(s, theme), textColor(s, theme, disabled), align);
}

inline void fillRound(graph_t* g, int x, int y, int w, int h, int radius, uint32_t color) {
	if(w <= 0 || h <= 0)
		return;
	if(radius > w / 2)
		radius = w / 2;
	if(radius > h / 2)
		radius = h / 2;
	if(radius > 1)
		graph_fill_round(g, x, y, w, h, radius, color);
	else
		graph_fill_rect(g, x, y, w, h, color);
}

inline void contourRound(graph_t* g, int x, int y, int w, int h, int radius,
		int width, uint32_t color) {
	if(w <= 0 || h <= 0 || width <= 0)
		return;
	if(radius > w / 2)
		radius = w / 2;
	if(radius > h / 2)
		radius = h / 2;
	if(radius > 1)
		graph_round(g, x, y, w, h, radius, width, color);
	else
		for(int i = 0; i < width; i++)
			graph_rect(g, x + i, y + i, w - 2 * i, h - 2 * i, color);
}

inline void checkMark(graph_t* g, const grect_t& box, uint32_t color) {
	int w = box.w, h = box.h;
	int t = w > 12 ? 2 : 1;
	int x1 = box.x + w * 24 / 100;
	int y1 = box.y + h * 52 / 100;
	int x2 = box.x + w * 43 / 100;
	int y2 = box.y + h * 71 / 100;
	int x3 = box.x + w * 77 / 100;
	int y3 = box.y + h * 30 / 100;
	if(t > 1) {
		graph_wline(g, x1, y1, x2, y2, t, color);
		graph_wline(g, x2, y2, x3, y3, t, color);
	}
	else {
		graph_line(g, x1, y1, x2, y2, color);
		graph_line(g, x2, y2, x3, y3, color);
	}
}

inline void minusMark(graph_t* g, const grect_t& box, uint32_t color) {
	int t = box.w > 12 ? 2 : 1;
	int y = box.y + box.h / 2;
	int x1 = box.x + box.w * 25 / 100;
	int x2 = box.x + box.w * 75 / 100 - 1;
	if(t > 1)
		graph_fill_rect(g, x1, y - 1, x2 - x1 + 1, 2, color);
	else
		graph_line(g, x1, y, x2, y, color);
}

inline void ellipseFill(graph_t* g, int cx, int cy, int radius, uint32_t color) {
	if(radius > 0)
		graph_fill_circle(g, cx, cy, radius, color);
}

}
}

#endif
