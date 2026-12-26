/* KitBasic.cc -- EWUI Kit basic display components for Widget++ */
#include "KitInternal.h"

using namespace std;
using namespace Ewok::Kit;

namespace Ewok {

/* ------------------------------------------------------------------ */
/* Icon drawing                                                        */
/* ------------------------------------------------------------------ */
void kitDrawIcon(graph_t* g, KitIcon icon, int x, int y, int size, uint32_t color) {
	if(g == NULL || icon == IconNone || size <= 0)
		return;
	float s = (float)size / 24.0f;
	#define PX(v) (x + (int)((v) * s + 0.5f))
	#define PY(v) (y + (int)((v) * s + 0.5f))
	int th = size >= 18 ? 2 : 1;
	#define LINE(x1,y1,x2,y2) graph_wline(g, PX(x1), PY(y1), PX(x2), PY(y2), th, color)
	switch(icon) {
	case IconCheck:
		LINE(4,12,10,18); LINE(10,18,20,6);
		break;
	case IconClose:
		LINE(5,5,19,19); LINE(19,5,5,19);
		break;
	case IconPlus:
		LINE(12,4,12,20); LINE(4,12,20,12);
		break;
	case IconMinus:
		LINE(4,12,20,12);
		break;
	case IconSearch: {
		int r = (int)(6 * s);
		graph_arc(g, PX(10), PY(10), r, th, 0, 360, color);
		LINE(15,15,21,21);
		break;
	}
	case IconChevronDown:
		LINE(5,9,12,16); LINE(12,16,19,9);
		break;
	case IconChevronUp:
		LINE(5,15,12,8); LINE(12,8,19,15);
		break;
	case IconChevronLeft:
		LINE(15,5,8,12); LINE(8,12,15,19);
		break;
	case IconChevronRight:
		LINE(9,5,16,12); LINE(16,12,9,19);
		break;
	case IconInfo: {
		int r = (int)(9 * s);
		graph_arc(g, PX(12), PY(12), r, th, 0, 360, color);
		LINE(12,11,12,17);
		fillR(g, PX(11), PY(7), th > 1 ? 2 : 1, th > 1 ? 2 : 1, 1, color);
		break;
	}
	case IconWarning:
		LINE(12,3,21,20); LINE(21,20,3,20); LINE(3,20,12,3);
		LINE(12,9,12,14);
		fillR(g, PX(12), PY(16), 2, 2, 1, color);
		break;
	case IconError:
	case IconSuccess: {
		int r = (int)(9 * s);
		graph_arc(g, PX(12), PY(12), r, th, 0, 360, color);
		if(icon == IconError) {
			LINE(9,9,15,15); LINE(15,9,9,15);
		}
		else {
			LINE(8,12,11,15); LINE(11,15,16,9);
		}
		break;
	}
	case IconStar: {
		static const int pts[10][2] = {{12,3},{14,9},{21,9},{15,13},{17,20},{12,16},{7,20},{9,13},{3,9},{10,9}};
		for(int i = 0; i < 10; i++) {
			int j = (i + 1) % 10;
			LINE(pts[i][0], pts[i][1], pts[j][0], pts[j][1]);
		}
		break;
	}
	case IconHeart: {
		int r = (int)(4 * s);
		graph_fill_circle(g, PX(8), PY(9), r, color);
		graph_fill_circle(g, PX(16), PY(9), r, color);
		LINE(4,11,12,20); LINE(12,20,20,11);
		graph_fill_circle(g, PX(12), PY(12), (int)(5 * s), color);
		break;
	}
	case IconSettings: {
		int r = (int)(3 * s);
		graph_arc(g, PX(12), PY(12), r, th, 0, 360, color);
		for(int i = 0; i < 8; i++) {
			float a = i * 3.14159f / 4.0f;
			int x1 = PX(12 + (int)(6 * cosf(a)));
			int y1 = PY(12 + (int)(6 * sinf(a)));
			int x2 = PX(12 + (int)(9 * cosf(a)));
			int y2 = PY(12 + (int)(9 * sinf(a)));
			graph_wline(g, x1, y1, x2, y2, th, color);
		}
		break;
	}
	case IconUser: {
		graph_arc(g, PX(12), PY(8), (int)(4 * s), th, 0, 360, color);
		graph_arc(g, PX(12), PY(21), (int)(8 * s), th, 180, 360, color);
		break;
	}
	case IconHome: {
		LINE(3,12,12,4); LINE(12,4,21,12);
		LINE(6,10,6,20); LINE(18,10,18,20); LINE(6,20,18,20);
		LINE(10,20,10,14); LINE(14,20,14,14);
		break;
	}
	case IconBell: {
		graph_arc(g, PX(12), PY(11), (int)(6 * s), th, 180, 360, color);
		LINE(6,11,6,16); LINE(18,11,18,16); LINE(5,16,19,16);
		graph_arc(g, PX(12), PY(16), (int)(2 * s), th, 0, 180, color);
		break;
	}
	case IconCalendar: {
		strokeR(g, PX(4), PY(6), (int)(16 * s), (int)(14 * s), 2, th, color);
		LINE(4,10,20,10); LINE(8,3,8,7); LINE(16,3,16,7);
		break;
	}
	case IconClock: {
		graph_arc(g, PX(12), PY(12), (int)(9 * s), th, 0, 360, color);
		LINE(12,7,12,12); LINE(12,12,16,14);
		break;
	}
	case IconCopy: {
		strokeR(g, PX(8), PY(8), (int)(11 * s), (int)(12 * s), 2, th, color);
		LINE(5,16,5,4); LINE(5,4,15,4);
		break;
	}
	case IconTrash: {
		LINE(5,7,19,7); LINE(9,7,9,4); LINE(15,7,15,4);
		strokeR(g, PX(6), PY(7), (int)(12 * s), (int)(13 * s), 1, th, color);
		LINE(10,11,10,17); LINE(14,11,14,17);
		break;
	}
	case IconFolder: {
		strokeR(g, PX(3), PY(6), (int)(18 * s), (int)(13 * s), 2, th, color);
		LINE(3,10,21,10); LINE(4,6,10,6);
		break;
	}
	case IconFile: {
		strokeR(g, PX(6), PY(3), (int)(12 * s), (int)(18 * s), 2, th, color);
		LINE(9,9,15,9); LINE(9,13,15,13); LINE(9,17,13,17);
		break;
	}
	case IconPlay: {
		LINE(7,4,19,12); LINE(19,12,7,20); LINE(7,20,7,4);
		break;
	}
	case IconPause: {
		fillR(g, PX(7), PY(5), th, (int)(14 * s), 1, color);
		fillR(g, PX(15), PY(5), th, (int)(14 * s), 1, color);
		break;
	}
	case IconArrowUp:
		LINE(12,20,12,4); LINE(5,11,12,4); LINE(12,4,19,11);
		break;
	case IconArrowDown:
		LINE(12,4,12,20); LINE(5,13,12,20); LINE(12,20,19,13);
		break;
	case IconArrowLeft:
		LINE(20,12,4,12); LINE(11,5,4,12); LINE(4,12,11,19);
		break;
	case IconArrowRight:
		LINE(4,12,20,12); LINE(13,5,20,12); LINE(20,12,13,19);
		break;
	case IconMenu:
		LINE(4,7,20,7); LINE(4,12,20,12); LINE(4,17,20,17);
		break;
	case IconMore: {
		int r = size >= 18 ? 2 : 1;
		graph_fill_circle(g, PX(6), PY(12), r, color);
		graph_fill_circle(g, PX(12), PY(12), r, color);
		graph_fill_circle(g, PX(18), PY(12), r, color);
		break;
	}
	case IconEdit:
		LINE(4,20,8,19); LINE(8,19,20,7); LINE(20,7,17,4); LINE(17,4,5,16); LINE(5,16,4,20);
		break;
	case IconMic: {
		strokeR(g, PX(9), PY(3), (int)(6 * s), (int)(11 * s), 3, th, color);
		graph_arc(g, PX(12), PY(11), (int)(6 * s), th, 0, 180, color);
		LINE(12,17,12,21); LINE(8,21,16,21);
		break;
	}
	case IconSend:
		LINE(3,20,21,12); LINE(21,12,3,4); LINE(3,4,8,12); LINE(8,12,3,20);
		break;
	case IconDownload:
		LINE(12,3,12,16); LINE(6,10,12,16); LINE(12,16,18,10);
		LINE(5,20,19,20);
		break;
	case IconUpload:
		LINE(12,16,12,3); LINE(6,9,12,3); LINE(12,3,18,9);
		LINE(5,20,19,20);
		break;
	case IconMail:
		strokeR(g, PX(3), PY(6), (int)(18 * s), (int)(12 * s), 2, th, color);
		LINE(4,7,12,13); LINE(12,13,20,7);
		break;
	case IconLock: {
		strokeR(g, PX(6), PY(11), (int)(12 * s), (int)(9 * s), 2, th, color);
		graph_arc(g, PX(12), PY(11), (int)(4 * s), th, 180, 360, color);
		LINE(8,11,8,10); LINE(16,11,16,10); LINE(12,14,12,17);
		break;
	}
	default:
		fillR(g, PX(10), PY(10), (int)(4 * s), (int)(4 * s), 1, color);
		break;
	}
	#undef LINE
	#undef PX
	#undef PY
}

Icon::Icon(KitIcon ic): icon(ic) { alpha = true; }
void Icon::setIcon(KitIcon ic) { icon = ic; update(); }
void Icon::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t c = styleTextColor(s, C_BODY);
	int pad = ControlUtil::insetLeft(s);
	int size = r.w - pad * 2;
	if(r.h - pad * 2 < size)
		size = r.h - pad * 2;
	if(size <= 0)
		return;
	kitDrawIcon(g, icon, r.x + (r.w - size) / 2, r.y + (r.h - size) / 2, size, c);
}

/* ------------------------------------------------------------------ */
Badge::Badge(const string& t, bool withDot): text(t), dot(withDot) {}
void Badge::setText(const string& t) { text = t; update(); }
void Badge::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	bool styled = hasStyle();
	if(styled)
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t fg = styleTextColor(s, 0xffffffff);
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background : C_INDIGO;
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 11;
	int pad = 8;
	int dotW = dot ? 10 : 0;
	int tw = textW(text, fs) + pad * 2 + dotW;
	if(!styled || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, r.h / 2, bg);
	if(dot) {
		graph_fill_circle(g, r.x + pad + 3, r.y + r.h / 2, 3, fg);
	}
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int tx = r.x + pad + dotW;
	if(r.w > tw && s == NULL)
		tx = r.x + (r.w - tw) / 2 + pad + dotW;
	Kit::text(g, text, tx, r.y + (r.h - m.height) / 2, fs, fg, true);
}

/* ------------------------------------------------------------------ */
Tag::Tag(const string& t, bool closeable): text(t), closable(closeable) { alpha = true; }
void Tag::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t fg = styleTextColor(s, 0xff334155);
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background : C_SOFT;
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 12;
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 6, bg);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int tx = r.x + 8;
	Kit::text(g, text, tx, r.y + (r.h - m.height) / 2, fs, fg);
	if(closable) {
		int cx = r.x + r.w - 12;
		int cy = r.y + r.h / 2;
		graph_wline(g, cx - 3, cy - 3, cx + 3, cy + 3, 1, C_FAINT);
		graph_wline(g, cx + 3, cy - 3, cx - 3, cy + 3, 1, C_FAINT);
	}
}
bool Tag::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK && closable) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.x >= area.w - 22 && onClose)
			onClose();
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
Kbd::Kbd(const string& t): text(t) { alpha = true; }
void Kbd::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t fg = styleTextColor(s, 0xff334155);
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 5, C_SOFT);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 5, 1, 0xffcbd5e1);
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 11;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int tw = textW(text, fs);
	Kit::text(g, text, r.x + (r.w - tw) / 2, r.y + (r.h - m.height) / 2, fs, fg, true);
}

/* ------------------------------------------------------------------ */
Alert::Alert(const string& t, const string& m, KitAlertVariant v)
	: title(t), message(m), variant(v), dismissible(false) {}
void Alert::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	uint32_t fg, bg, accent;
	switch(variant) {
	case AlertSuccess: fg = C_EMERALD_D; bg = C_EMERALD_L; accent = C_EMERALD; break;
	case AlertWarning: fg = C_AMBER_D; bg = C_AMBER_L; accent = C_AMBER; break;
	case AlertError: fg = C_ROSE_D; bg = C_ROSE_L; accent = C_ROSE; break;
	default: fg = C_INDIGO_D; bg = C_INDIGO_L; accent = C_INDIGO; break;
	}
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, bg);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, mix(accent, 0xffffffff, 65));
	KitIcon ic = variant == AlertSuccess ? IconSuccess : variant == AlertWarning ? IconWarning :
			variant == AlertError ? IconError : IconInfo;
	kitDrawIcon(g, ic, r.x + 12, r.y + 11, 18, accent);
	int tx = r.x + 38;
	int tw = r.w - 38 - (dismissible ? 26 : 12);
	int y = r.y + 10;
	if(!title.empty()) {
		text(g, title, tx, y, 14, fg, true);
		y += 19;
	}
	if(!message.empty()) {
		text(g, message, tx, y, 12, mix(fg, 0xffffffff, 18));
	}
	(void)tw;
	if(dismissible) {
		int cx = r.x + r.w - 16, cy = r.y + 14;
		graph_wline(g, cx - 3, cy - 3, cx + 3, cy + 3, 1, fg);
		graph_wline(g, cx + 3, cy - 3, cx - 3, cy + 3, 1, fg);
	}
}
bool Alert::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK && dismissible) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.x >= area.w - 28 && p.y <= 28 && onDismiss) onDismiss();
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
Spinner::Spinner(): phase(0) { alpha = true; }
void Spinner::doTimer(uint32_t fps, uint32_t steps) {
	phase = (phase + 1) % 12;
	update();
	Widget::doTimer(fps, steps);
}
void Spinner::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t c = styleTextColor(s, C_INDIGO);
	int size = r.w < r.h ? r.w : r.h;
	int thick = size >= 24 ? 3 : 2;
	int rad = size / 2 - thick;
	if(rad <= 2)
		return;
	int cx = r.x + r.w / 2, cy = r.y + r.h / 2;
	graph_arc(g, cx, cy, rad, thick, 0, 360, mix(c, 0xffffffff, 78));
	float start = (phase * 30.0f);
	for(int i = 0; i < 3; i++)
		graph_arc(g, cx, cy, rad, thick, start + i * 22, start + i * 22 + 22, c);
}

Skeleton::Skeleton() { alpha = true; }
void Skeleton::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, 0xffe2e8f0);
}

Shimmer::Shimmer(): phase(0) { alpha = true; }
void Shimmer::doTimer(uint32_t fps, uint32_t steps) {
	phase = (phase + 3) % 100;
	update();
	Widget::doTimer(fps, steps);
}
void Shimmer::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, 0xffe2e8f0);
	grect_t old = g->clip;
	graph_set_clip(g, r.x, r.y, r.w, r.h);
	int band = r.w / 3;
	if(band < 12) band = 12;
	int x = r.x - band + (r.w + band) * phase / 100;
	uint32_t light = 0x66ffffff;
	fillR(g, x, r.y, band, r.h, 8, light);
	fillR(g, x + band / 3, r.y, band / 2, r.h, 6, 0x44ffffff);
	g->clip = old;
}

/* ------------------------------------------------------------------ */
Empty::Empty(const string& t, const string& d, KitIcon ic): title(t), description(d), icon(ic) { alpha = true; }
void Empty::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int cx = r.x + r.w / 2;
	int y = r.y + r.h / 2 - 34;
	int circleR = 24;
	if(circleR * 2 > r.w) circleR = r.w / 2;
	fillR(g, cx - circleR, y, circleR * 2, circleR * 2, circleR, C_SOFT);
	kitDrawIcon(g, icon, cx - 11, y + circleR - 11, 22, C_MUTED);
	int ty = y + circleR * 2 + 10;
	if(!title.empty()) {
		int tw = textW(title, 15);
		text(g, title, cx - tw / 2, ty, 15, C_BODY, true);
		ty += 22;
	}
	if(!description.empty()) {
		int dw = textW(description, 12);
		text(g, description, cx - dw / 2, ty, 12, C_MUTED);
	}
}

/* ------------------------------------------------------------------ */
Marker::Marker(const string& t): text(t) { alpha = true; }
void Marker::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int fs = 12;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int tw = textW(text, fs);
	int cy = r.y + r.h / 2;
	int gap = 10;
	if(tw > 0) {
		int tx = r.x + (r.w - tw) / 2;
		graph_fill_rect(g, r.x, cy, tx - gap - r.x, 1, C_LINE);
		graph_fill_rect(g, tx + tw + gap, cy, r.x + r.w - (tx + tw + gap), 1, C_LINE);
		Kit::text(g, text, tx, r.y + (r.h - m.height) / 2, fs, C_MUTED);
	}
	else {
		graph_fill_rect(g, r.x, cy, r.w, 1, C_LINE);
	}
}

/* ------------------------------------------------------------------ */
Bubble::Bubble(const string& t, bool rightSide): text(t), rightAligned(rightSide) { alpha = true; }
void Bubble::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background :
			(rightAligned ? C_INDIGO : C_SOFT);
	uint32_t fg = styleTextColor(s, rightAligned ? 0xffffffff : C_BODY);
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, bg);
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 13;
	int tw = textW(text, fs);
	int bw = tw + 24;
	if(bw > r.w) bw = r.w;
	int bx = rightAligned ? r.x + r.w - bw : r.x;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	Kit::text(g, text, bx + 12, r.y + (r.h - m.height) / 2, fs, fg);
}

/* ------------------------------------------------------------------ */
Attachment::Attachment(const string& n, const string& sz): name(n), sizeText(sz), removable(true) { alpha = true; }
void Attachment::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
	fillR(g, r.x + 8, r.y + (r.h - 34) / 2, 34, 34, 8, C_INDIGO_L);
	kitDrawIcon(g, IconFile, r.x + 17, r.y + (r.h - 16) / 2, 16, C_INDIGO);
	MarkdownMath::Metrics m1 = MarkdownMath::fontMetrics(font(), 13);
	text(g, name, r.x + 50, r.y + r.h / 2 - m1.height - 1, 13, C_BODY, true);
	text(g, sizeText, r.x + 50, r.y + r.h / 2 + 2, 11, C_MUTED);
	if(removable) {
		int cx = r.x + r.w - 18, cy = r.y + r.h / 2;
		graph_wline(g, cx - 3, cy - 3, cx + 3, cy + 3, 1, C_FAINT);
		graph_wline(g, cx + 3, cy - 3, cx - 3, cy + 3, 1, C_FAINT);
	}
}
bool Attachment::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK && removable) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.x >= area.w - 28 && onRemove) onRemove();
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
Clipboard::Clipboard(const string& value, const string& caption)
	: text(value), label(caption), copied(false), timerMs(0) { alpha = true; }
void Clipboard::doTimer(uint32_t fps, uint32_t steps) {
	if(copied) {
		timerMs += 16;
		if(timerMs > 1600) {
			copied = false;
			timerMs = 0;
			update();
		}
	}
	Widget::doTimer(fps, steps);
}
void Clipboard::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background :
			(copied ? C_EMERALD : C_INDIGO);
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, bg);
	if(copied)
		kitDrawIcon(g, IconCheck, r.x + 10, r.y + (r.h - 14) / 2, 14, 0xffffffff);
	else
		kitDrawIcon(g, IconCopy, r.x + 10, r.y + (r.h - 14) / 2, 14, 0xffffffff);
	string caption = copied ? "Copied" : label;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
	Kit::text(g, caption, r.x + 30, r.y + (r.h - m.height) / 2, 12, 0xffffffff, true);
}
bool Clipboard::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		copied = true;
		timerMs = 0;
		update();
		if(onCopied) onCopied(text);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
GroupBox::GroupBox(const string& t): title(t) {
	setType(Container::VERTICAL);
	alpha = true;
	setClass("w-full pt-3");
}
void GroupBox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else
		strokeR(g, r.x, r.y + 8, r.w, r.h - 8, 10, 1, C_LINE);
	if(!title.empty()) {
		int tw = textW(title, 12);
		int tx = r.x + 12;
		graph_fill_rect(g, tx - 4, r.y, tw + 8, 10, C_SURFACE);
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
		text(g, title, tx, r.y - m.height / 2 + 4, 12, C_MUTED, true);
	}
}

/* ------------------------------------------------------------------ */
DescriptionList::DescriptionList() { alpha = true; }
void DescriptionList::addItem(const string& key, const string& value) {
	keys.push_back(key);
	values.push_back(value);
	update();
}
void DescriptionList::clear() { keys.clear(); values.clear(); update(); }
void DescriptionList::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int rowH = 30;
	int y = r.y;
	for(size_t i = 0; i < keys.size(); i++) {
		if(y + rowH > r.y + r.h)
			break;
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
		text(g, keys[i], r.x + 4, y + (rowH - m.height) / 2, 12, C_MUTED);
		int vw = textW(values[i], 12);
		text(g, values[i], r.x + r.w - vw - 4, y + (rowH - m.height) / 2, 12, C_BODY, true);
		if(i + 1 < keys.size())
			graph_fill_rect(g, r.x, y + rowH - 1, r.w, 1, C_LINE);
		y += rowH;
	}
}

/* ------------------------------------------------------------------ */
DiffView::DiffView(): showNumbers(true) { alpha = true; }
void DiffView::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	grect_t old = g->clip;
	graph_set_clip(g, r.x, r.y, r.w, r.h);
	int rowH = 20;
	int y = r.y;
	for(size_t i = 0; i < lines.size(); i++) {
		if(y + rowH > r.y + r.h)
			break;
		const DiffLine& ln = lines[i];
		uint32_t bg = ln.kind == 1 ? C_EMERALD_L : (ln.kind == 2 ? C_ROSE_L : 0xffffffff);
		uint32_t fg = ln.kind == 1 ? C_EMERALD_D : (ln.kind == 2 ? C_ROSE_D : C_BODY);
		graph_fill_rect(g, r.x, y, r.w, rowH, bg);
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
		int tx = r.x + 8;
		if(showNumbers) {
			char buf[16];
			snprintf(buf, sizeof(buf), "%3d", (int)i + 1);
			text(g, buf, r.x + 8, y + (rowH - m.height) / 2, 11, C_FAINT);
			tx = r.x + 44;
		}
		const char* sign = ln.kind == 1 ? "+ " : (ln.kind == 2 ? "- " : "  ");
		text(g, string(sign) + ln.text, tx, y + (rowH - m.height) / 2, 12, fg);
		y += rowH;
	}
	g->clip = old;
}

/* ------------------------------------------------------------------ */
Rating::Rating(int v, int maxV): value(v), maxValue(maxV > 0 ? maxV : 5) { alpha = true; }
void Rating::setValue(int v, bool notify) {
	if(v < 0) v = 0;
	if(v > maxValue) v = maxValue;
	if(v == value) return;
	value = v;
	update();
	if(notify && onChange) onChange(value);
}
void Rating::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int size = r.h - 4;
	if(size > 20) size = 20;
	if(size < 8) size = 8;
	int gap = 3;
	for(int i = 0; i < maxValue; i++) {
		int x = r.x + 2 + i * (size + gap);
		kitDrawIcon(g, IconStar, x, r.y + (r.h - size) / 2, size,
				i < value ? C_AMBER : 0xffcbd5e1);
	}
}
bool Rating::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int size = area.h - 4;
		if(size > 20) size = 20;
		int idx = (p.x - 2) / (size + 3) + 1;
		if(idx < 0) idx = 0;
		if(idx > maxValue) idx = maxValue;
		setValue(idx, true);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
Stepper::Stepper(): active(0) { alpha = true; }
void Stepper::setActive(int i, bool notify) {
	if(i < 0) i = 0;
	if(i >= (int)steps.size()) i = (int)steps.size() - 1;
	if(i < 0) i = 0;
	if(i == active) return;
	active = i;
	update();
	if(notify && onChange) onChange(active);
}
void Stepper::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int n = (int)steps.size();
	if(n <= 0) return;
	int cy = r.y + 14;
	int radius = 10;
	int left = r.x + 16, right = r.x + r.w - 16;
	int span = n > 1 ? (right - left) / (n - 1) : 0;
	for(int i = 0; i < n - 1; i++) {
		int x1 = left + span * i + radius;
		int x2 = left + span * (i + 1) - radius;
		graph_fill_rect(g, x1, cy - 1, x2 - x1, 2, i < active ? C_INDIGO : C_LINE);
	}
	for(int i = 0; i < n; i++) {
		int cx = left + span * i;
		uint32_t bg = i < active ? C_INDIGO : (i == active ? C_INDIGO : 0xffffffff);
		uint32_t fg = i <= active ? 0xffffffff : C_MUTED;
		graph_fill_circle(g, cx, cy, radius, i <= active ? bg : C_LINE);
		if(i > active)
			graph_fill_circle(g, cx, cy, radius - 1, 0xffffffff);
		char buf[8];
		snprintf(buf, sizeof(buf), "%d", i + 1);
		int tw = textW(buf, 11);
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 11);
		text(g, buf, cx - tw / 2, cy - m.height / 2, 11, i <= active ? 0xffffffff : C_MUTED, true);
		int lw = textW(steps[i], 11);
		text(g, steps[i], cx - lw / 2, cy + radius + 6, 11, i == active ? C_BODY : C_MUTED, i == active);
	}
}
bool Stepper::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK && steps.size() > 0) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int n = (int)steps.size();
		int left = 16, right = area.w - 16;
		int span = n > 1 ? (right - left) / (n - 1) : 1;
		int idx = span > 0 ? (p.x - left + span / 2) / span : 0;
		setActive(idx, true);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
StatusBar::StatusBar(const string& l, const string& c, const string& r)
	: leftText(l), centerText(c), rightText(r) {}
void StatusBar::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		graph_fill_rect(g, r.x, r.y, r.w, r.h, C_SOFT2);
	if(s == NULL || s->borderWidth <= 0)
		graph_fill_rect(g, r.x, r.y, r.w, 1, C_LINE);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 11);
	int y = r.y + (r.h - m.height) / 2;
	if(!leftText.empty())
		text(g, leftText, r.x + 10, y, 11, C_MUTED);
	if(!centerText.empty()) {
		int tw = textW(centerText, 11);
		text(g, centerText, r.x + (r.w - tw) / 2, y, 11, C_MUTED);
	}
	if(!rightText.empty()) {
		int tw = textW(rightText, 11);
		text(g, rightText, r.x + r.w - 10 - tw, y, 11, C_MUTED);
	}
}

/* ------------------------------------------------------------------ */
Sidebar::Sidebar(): selected(-1), itemHeight(32) { alpha = true; }
void Sidebar::addItem(const string& label, KitIcon icon) {
	items.push_back(label);
	icons.push_back(icon);
	update();
}
void Sidebar::setSelected(int i, bool notify) {
	if(i < -1 || i >= (int)items.size()) return;
	if(i == selected) return;
	selected = i;
	update();
	if(notify && onChange) onChange(selected);
}
void Sidebar::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int y = r.y + 4;
	for(size_t i = 0; i < items.size(); i++) {
		if(y + itemHeight > r.y + r.h)
			break;
		bool sel = ((int)i == selected);
		if(sel)
			fillR(g, r.x + 4, y, r.w - 8, itemHeight, 8, C_INDIGO_L);
		int tx = r.x + 12;
		if(icons[i] != IconNone) {
			kitDrawIcon(g, icons[i], r.x + 10, y + (itemHeight - 16) / 2, 16,
					sel ? C_INDIGO : C_MUTED);
			tx = r.x + 32;
		}
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
		text(g, items[i], tx, y + (itemHeight - m.height) / 2, 13,
				sel ? C_INDIGO_D : C_BODY, sel);
		y += itemHeight;
	}
}
bool Sidebar::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int idx = (p.y - 4) / itemHeight;
		if(idx >= 0 && idx < (int)items.size())
			setSelected(idx, true);
		return true;
	}
	return Widget::onMouse(ev);
}

} /* namespace Ewok */
