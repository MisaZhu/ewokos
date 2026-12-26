#ifndef WIDGET_KIT_INTERNAL_HH
#define WIDGET_KIT_INTERNAL_HH

#include <Widget/Kit.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>
#include <x++/X.h>
#include <x++/XTheme.h>
#include <graph/graph.h>
#include <font/font.h>
#include "MarkdownMath.h"
#include <stdio.h>
#include <string.h>
#include <algorithm>
#include <utility>
#include <math.h>

namespace Ewok {
namespace Kit {

static const uint32_t C_TEXT = 0xff0f172a;
static const uint32_t C_BODY = 0xff1e293b;
static const uint32_t C_MUTED = 0xff64748b;
static const uint32_t C_FAINT = 0xff94a3b8;
static const uint32_t C_LINE = 0xffe2e8f0;
static const uint32_t C_SURFACE = 0xffffffff;
static const uint32_t C_SOFT = 0xfff1f5f9;
static const uint32_t C_SOFT2 = 0xfff8fafc;
static const uint32_t C_INDIGO = 0xff6366f1;
static const uint32_t C_INDIGO_D = 0xff4338ca;
static const uint32_t C_INDIGO_L = 0xffeef2ff;
static const uint32_t C_SKY = 0xff0ea5e9;
static const uint32_t C_SKY_L = 0xffe0f2fe;
static const uint32_t C_EMERALD = 0xff10b981;
static const uint32_t C_EMERALD_D = 0xff047857;
static const uint32_t C_EMERALD_L = 0xffecfdf5;
static const uint32_t C_AMBER = 0xfff59e0b;
static const uint32_t C_AMBER_D = 0xffb45309;
static const uint32_t C_AMBER_L = 0xfffffbeb;
static const uint32_t C_ROSE = 0xfff43f5e;
static const uint32_t C_ROSE_D = 0xffbe123c;
static const uint32_t C_ROSE_L = 0xfffff1f2;
static const uint32_t C_VIOLET = 0xff8b5cf6;

inline font_t* font() {
	static font_t* f = NULL;
	if(f == NULL) {
		f = font_new("system-cn", true);
		if(f == NULL)
			f = font_new("system", true);
	}
	return f;
}

inline int textW(const std::string& s, int size) {
	font_t* ft = font();
	if(ft == NULL)
		return (int)s.size() * size / 2;
	int w = 0;
	const char* p = s.c_str();
	while(*p != 0) {
		uint32_t cp = 0;
		int len = MarkdownMath::utf8Decode(p, cp);
		if(len <= 0)
			break;
		uint32_t cw = 0;
		font_char_size(cp, ft, (uint32_t)size, &cw, NULL);
		w += (int)cw;
		p += len;
	}
	return w;
}

inline void text(graph_t* g, const std::string& s, int x, int yTop, int size,
		uint32_t color, bool bold = false, bool italic = false) {
	font_t* ft = font();
	if(ft == NULL)
		return;
	const char* p = s.c_str();
	int penX = x;
	while(*p != 0) {
		uint32_t cp = 0;
		int len = MarkdownMath::utf8Decode(p, cp);
		if(len <= 0)
			break;
		uint32_t adv = 0;
		graph_draw_unicode_font_ex(g, penX, yTop, cp, ft, (uint32_t)size, color,
				bold ? 1 : 0, italic ? 1 : 0, &adv, NULL);
		penX += (int)adv;
		p += len;
	}
}

/* draw text vertically centred in rect; align: 0 left, 1 center, 2 right */
inline void textIn(graph_t* g, const std::string& s, const grect_t& r, int align,
		int size, uint32_t color, bool bold = false, int padX = 0) {
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), size);
	int w = textW(s, size);
	int x = r.x + padX;
	if(align == 1)
		x = r.x + (r.w - w) / 2;
	else if(align == 2)
		x = r.x + r.w - padX - w;
	int y = r.y + (r.h - m.height) / 2;
	text(g, s, x, y, size, color, bold);
}

inline void fillR(graph_t* g, int x, int y, int w, int h, int radius, uint32_t color) {
	if(w <= 0 || h <= 0)
		return;
	if(radius > 1)
		ControlUtil::fillRound(g, x, y, w, h, radius, color);
	else
		graph_fill_rect(g, x, y, w, h, color);
}

inline void strokeR(graph_t* g, int x, int y, int w, int h, int radius, int th, uint32_t color) {
	ControlUtil::contourRound(g, x, y, w, h, radius, th, color);
}

inline uint32_t mix(uint32_t a, uint32_t b, int pct) {
	if(pct < 0) pct = 0;
	if(pct > 100) pct = 100;
	uint32_t r = (color_r(a) * pct + color_r(b) * (100 - pct)) / 100;
	uint32_t gg = (color_g(a) * pct + color_g(b) * (100 - pct)) / 100;
	uint32_t bl = (color_b(a) * pct + color_b(b) * (100 - pct)) / 100;
	return argb(0xff, r, gg, bl);
}

inline uint32_t styleTextColor(const Style* s, uint32_t fallback) {
	if(s != NULL && s->hasColor)
		return s->color;
	return fallback;
}

inline void chipText(graph_t* g, const std::string& s, int x, int y, int h, int size,
		uint32_t color) {
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), size);
	text(g, s, x, y + (h - m.height) / 2, size, color);
}

inline void drawSwitchTrack(graph_t* g, int x, int y, int w, int h, bool on) {
	uint32_t bg = on ? C_INDIGO : 0xffcbd5e1;
	fillR(g, x, y, w, h, h / 2, bg);
	int knob = h - 4;
	int kx = on ? x + w - knob - 2 : x + 2;
	fillR(g, kx, y + 2, knob, knob, knob / 2, 0xffffffff);
}

} /* namespace Kit */
} /* namespace Ewok */

#endif
