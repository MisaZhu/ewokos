/* KitLayout.cc -- EWUI Kit layout & advanced components for Widget++ */
#include "KitInternal.h"
#include "KitChoice.h"
#include <ewoksys/keydef.h>

using namespace std;
using namespace Ewok::Kit;

namespace Ewok {

namespace {

/* ------------------------------------------------------------------ */
/* Shared helpers                                                      */
/* ------------------------------------------------------------------ */
static int clampI(int v, int lo, int hi) {
	if(v < lo) return lo;
	if(v > hi) return hi;
	return v;
}

static void drawClippedText(graph_t* g, const string& s, int x, int y, int maxW,
		int size, uint32_t color, bool bold = false) {
	font_t* ft = font();
	if(ft == NULL || maxW <= 0)
		return;
	const char* p = s.c_str();
	int penX = x;
	while(*p != 0) {
		uint32_t cp = 0;
		int len = MarkdownMath::utf8Decode(p, cp);
		if(len <= 0)
			break;
		uint32_t cw = 0;
		font_char_size(cp, ft, (uint32_t)size, &cw, NULL);
		if(penX + (int)cw > x + maxW)
			break;
		graph_draw_unicode_font_ex(g, penX, y, cp, ft, (uint32_t)size, color,
				bold ? 1 : 0, 0, &cw, NULL);
		penX += (int)cw;
		p += len;
	}
}

/* word/character wrap at maxW pixels */
static void wrapTextLines(const string& s, int size, int maxW, vector<string>& out) {
	out.clear();
	if(maxW < 16)
		maxW = 16;
	size_t start = 0;
	for(size_t i = 0; i <= s.size(); i++) {
		if(i != s.size() && s[i] != '\n')
			continue;
		string para = s.substr(start, i - start);
		start = i + 1;
		if(para.empty()) {
			out.push_back(string());
			continue;
		}
		string cur;
		int curW = 0;
		size_t lastSpace = string::npos;
		const char* p = para.c_str();
		while(*p != 0) {
			uint32_t cp = 0;
			int len = MarkdownMath::utf8Decode(p, cp);
			if(len <= 0)
				break;
			uint32_t cw = 0;
			if(font() != NULL)
				font_char_size(cp, font(), (uint32_t)size, &cw, NULL);
			if(curW + (int)cw > maxW && !cur.empty()) {
				if(lastSpace != string::npos && lastSpace + 1 < cur.size()) {
					string carry = cur.substr(lastSpace + 1);
					out.push_back(cur.substr(0, lastSpace));
					cur = carry;
					curW = textW(cur, size);
					lastSpace = string::npos;
				}
				else {
					out.push_back(cur);
					cur.clear();
					curW = 0;
					lastSpace = string::npos;
				}
				if(cp == ' ') {
					p += len;
					continue;
				}
			}
			cur.append(p, len);
			if(cp == ' ')
				lastSpace = cur.size() - 1;
			curW += (int)cw;
			p += len;
		}
		out.push_back(cur);
	}
	if(out.empty())
		out.push_back(string());
}

/* semi-transparent darkening of the whole rect (backdrop for modals) */
static void drawDim(graph_t* g, const grect_t& r) {
	if(g == NULL || r.w <= 0 || r.h <= 0)
		return;
	int x0 = r.x, y0 = r.y;
	int x1 = r.x + r.w, y1 = r.y + r.h;
	if(x0 < 0) x0 = 0;
	if(y0 < 0) y0 = 0;
	if(x1 > g->w) x1 = g->w;
	if(y1 > g->h) y1 = g->h;
	if(g->clip.w > 0 && g->clip.h > 0) {
		if(x0 < g->clip.x) x0 = g->clip.x;
		if(y0 < g->clip.y) y0 = g->clip.y;
		if(x1 > g->clip.x + g->clip.w) x1 = g->clip.x + g->clip.w;
		if(y1 > g->clip.y + g->clip.h) y1 = g->clip.y + g->clip.h;
	}
	for(int y = y0; y < y1; y++)
		for(int x = x0; x < x1; x++)
			graph_pixel_argb_raw(g, x, y, 96, 15, 23, 42);
}

static bool cellNumber(const string& s, float& out) {
	const char* p = s.c_str();
	while(*p == ' ') p++;
	if(*p == 0)
		return false;
	bool neg = false;
	if(*p == '-') { neg = true; p++; }
	int digits = 0;
	bool afterDot = false;
	float val = 0, frac = 0, div = 1;
	for(; *p != 0; p++) {
		char c = *p;
		if(c >= '0' && c <= '9') {
			digits++;
			if(afterDot) {
				div *= 10;
				frac += (c - '0') / div;
			}
			else
				val = val * 10 + (c - '0');
		}
		else if(c == '.' && !afterDot) {
			afterDot = true;
		}
		else
			return false;
	}
	if(digits == 0)
		return false;
	out = val + frac;
	if(neg)
		out = -out;
	return true;
}

static int compareCells(const string& a, const string& b) {
	float fa = 0, fb = 0;
	if(cellNumber(a, fa) && cellNumber(b, fb)) {
		if(fa < fb) return -1;
		if(fa > fb) return 1;
		return 0;
	}
	if(a < b) return -1;
	if(a > b) return 1;
	return 0;
}

/* ------------------------------------------------------------------ */
/* Dialog geometry / painting (shared by DialogBox + AlertDialogBox)   */
/* ------------------------------------------------------------------ */
struct DialogGeom {
	int cardX, cardY, cardW, cardH;
	int confirmX, confirmY, confirmW, confirmH;
	int cancelX, cancelY, cancelW, cancelH;
	bool hasCancel;
};

static DialogGeom dialogGeom(const grect_t& r, const string& title, const string& message,
		const string& confirmText, const string& cancelText, bool showCancel, bool hasIcon) {
	DialogGeom gm;
	int cardW = r.w - 40;
	if(cardW > 380) cardW = 380;
	if(cardW < 200) cardW = r.w - 8;
	if(cardW < 160) cardW = 160;
	int iconW = hasIcon ? 40 : 0;
	int contentW = cardW - 40 - iconW;
	if(contentW < 60) contentW = 60;
	vector<string> lines;
	if(!message.empty())
		wrapTextLines(message, 13, contentW, lines);
	MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), 15);
	MarkdownMath::Metrics bm = MarkdownMath::fontMetrics(font(), 13);
	int titleH = tm.height;
	int bodyH = (int)lines.size() * (bm.height + 4);
	int btnH = 32;
	int cardH = 20 + titleH + (bodyH > 0 ? 8 + bodyH : 0) + 18 + btnH + 20;
	gm.cardW = cardW;
	gm.cardH = cardH;
	gm.cardX = r.x + (r.w - cardW) / 2;
	gm.cardY = r.y + (r.h - cardH) / 2;
	if(gm.cardY < r.y + 8) gm.cardY = r.y + 8;
	gm.confirmW = textW(confirmText, 13) + 34;
	if(gm.confirmW < 76) gm.confirmW = 76;
	gm.confirmH = btnH;
	gm.cancelW = textW(cancelText, 13) + 34;
	if(gm.cancelW < 76) gm.cancelW = 76;
	gm.cancelH = btnH;
	gm.hasCancel = showCancel;
	gm.confirmX = gm.cardX + cardW - 20 - gm.confirmW;
	gm.confirmY = gm.cardY + cardH - 20 - btnH;
	gm.cancelX = gm.confirmX - 8 - gm.cancelW;
	gm.cancelY = gm.confirmY;
	return gm;
}

static void drawDialogCard(graph_t* g, const grect_t& r, const string& title,
		const string& message, const string& confirmText, const string& cancelText,
		bool showCancel, KitIcon icon, uint32_t accent, uint32_t iconBg) {
	drawDim(g, r);
	DialogGeom gm = dialogGeom(r, title, message, confirmText, cancelText, showCancel, icon != IconNone);
	/* soft drop shadow */
	fillR(g, gm.cardX + 2, gm.cardY + 4, gm.cardW, gm.cardH, 14, 0xffe2e8f0);
	fillR(g, gm.cardX, gm.cardY, gm.cardW, gm.cardH, 14, C_SURFACE);
	strokeR(g, gm.cardX, gm.cardY, gm.cardW, gm.cardH, 14, 1, C_LINE);
	int tx = gm.cardX + 20;
	if(icon != IconNone) {
		int cy = gm.cardY + 20 + 12;
		graph_fill_circle(g, gm.cardX + 36, cy, 16, iconBg);
		kitDrawIcon(g, icon, gm.cardX + 36 - 9, cy - 9, 18, accent);
		tx = gm.cardX + 62;
	}
	text(g, title, tx, gm.cardY + 20, 15, C_TEXT, true);
	if(!message.empty()) {
		int contentW = gm.cardX + gm.cardW - 20 - tx;
		if(contentW < 60) contentW = 60;
		vector<string> lines;
		wrapTextLines(message, 13, contentW, lines);
		MarkdownMath::Metrics bm = MarkdownMath::fontMetrics(font(), 13);
		MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), 15);
		int y = gm.cardY + 20 + tm.height + 8;
		for(size_t i = 0; i < lines.size(); i++) {
			if(y + bm.height > gm.confirmY - 8)
				break;
			text(g, lines[i], tx, y, 13, C_MUTED);
			y += bm.height + 4;
		}
	}
	fillR(g, gm.confirmX, gm.confirmY, gm.confirmW, gm.confirmH, 8, C_INDIGO);
	textIn(g, confirmText, {gm.confirmX, gm.confirmY, gm.confirmW, gm.confirmH}, 1, 13, 0xffffffff, true);
	if(showCancel) {
		fillR(g, gm.cancelX, gm.cancelY, gm.cancelW, gm.cancelH, 8, C_SURFACE);
		strokeR(g, gm.cancelX, gm.cancelY, gm.cancelW, gm.cancelH, 8, 1, C_LINE);
		textIn(g, cancelText, {gm.cancelX, gm.cancelY, gm.cancelW, gm.cancelH}, 1, 13, C_BODY, true);
	}
}

static void variantColors(KitAlertVariant v, uint32_t& fg, uint32_t& bg, uint32_t& accent, KitIcon& ic) {
	switch(v) {
	case AlertSuccess: fg = C_EMERALD_D; bg = C_EMERALD_L; accent = C_EMERALD; ic = IconSuccess; break;
	case AlertWarning: fg = 0xff92400e; bg = C_AMBER_L; accent = C_AMBER; ic = IconWarning; break;
	case AlertError: fg = C_ROSE_D; bg = C_ROSE_L; accent = C_ROSE; ic = IconError; break;
	default: fg = C_INDIGO_D; bg = C_INDIGO_L; accent = C_INDIGO; ic = IconInfo; break;
	}
	(void)fg;
}

/* ------------------------------------------------------------------ */
/* Message helpers                                                     */
/* ------------------------------------------------------------------ */
static void layoutMessageBox(const MessageData& m, int width, int& bubbleW, int& bubbleH,
		vector<string>& lines, int& totalH) {
	int size = 13;
	int maxBubbleW = width * 3 / 4;
	if(maxBubbleW < 140) maxBubbleW = width - 16;
	if(maxBubbleW < 60) maxBubbleW = 60;
	if(maxBubbleW > width) maxBubbleW = width;
	int inner = maxBubbleW - 20;
	if(inner < 40) inner = 40;
	wrapTextLines(m.text, size, inner, lines);
	int maxLineW = 0;
	for(size_t i = 0; i < lines.size(); i++) {
		int w = textW(lines[i], size);
		if(w > maxLineW) maxLineW = w;
	}
	bubbleW = maxLineW + 20;
	if(bubbleW < 56) bubbleW = 56;
	if(bubbleW > maxBubbleW) bubbleW = maxBubbleW;
	MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), size);
	int lineH = tm.height + 4;
	bubbleH = (int)lines.size() * lineH + 12;
	MarkdownMath::Metrics nm = MarkdownMath::fontMetrics(font(), 11);
	totalH = nm.height + 5 + bubbleH + 12;
}

static int drawMessageBox(graph_t* g, const MessageData& m, int x, int y, int width) {
	int bubbleW = 0, bubbleH = 0, totalH = 0;
	vector<string> lines;
	layoutMessageBox(m, width, bubbleW, bubbleH, lines, totalH);
	MarkdownMath::Metrics nm = MarkdownMath::fontMetrics(font(), 11);
	string cap = m.name;
	if(!m.time.empty())
		cap += "  " + m.time;
	int capW = textW(cap, 11);
	int capX = m.own ? x + width - capW : x + 4;
	text(g, cap, capX, y, 11, C_MUTED, true);
	int by = y + nm.height + 5;
	int bx = m.own ? x + width - bubbleW : x;
	uint32_t bg = m.own ? C_INDIGO : C_SOFT;
	uint32_t fg = m.own ? 0xffffffff : C_BODY;
	fillR(g, bx, by, bubbleW, bubbleH, 12, bg);
	if(!m.own)
		strokeR(g, bx, by, bubbleW, bubbleH, 12, 1, C_LINE);
	MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), 13);
	int ty = by + 6;
	for(size_t i = 0; i < lines.size(); i++) {
		text(g, lines[i], bx + 10, ty, 13, fg);
		ty += tm.height + 4;
	}
	return totalH;
}

/* ------------------------------------------------------------------ */
/* Editor syntax helpers                                               */
/* ------------------------------------------------------------------ */
static bool isCodeKeyword(const string& w) {
	static const char* kws[] = {
		"int", "void", "float", "double", "char", "bool", "const", "return",
		"if", "else", "for", "while", "switch", "case", "break", "continue",
		"struct", "class", "public", "private", "protected", "static", "new",
		"delete", "true", "false", "nullptr", "auto", "using", "namespace",
		"include", "define", "function", "let", "var", "import", "export",
		"async", "await", "def", "from", "template", "typename", "this", NULL
	};
	for(int i = 0; kws[i] != NULL; i++)
		if(w == kws[i])
			return true;
	return false;
}

static void drawCodeRest(graph_t* g, const char* s, int penX, int y, int size, uint32_t color) {
	font_t* ft = font();
	if(ft == NULL)
		return;
	while(*s != 0) {
		uint32_t cp = 0;
		int len = MarkdownMath::utf8Decode(s, cp);
		if(len <= 0)
			break;
		uint32_t cw = 0;
		graph_draw_unicode_font_ex(g, penX, y, cp, ft, (uint32_t)size, color, 0, 0, &cw, NULL);
		penX += (int)cw;
		s += len;
	}
}

static void drawCodeLine(graph_t* g, const string& line, int x, int y, int size) {
	const char* base = line.c_str();
	int len = (int)line.size();
	/* find comment start ('//' outside strings, or leading '#') */
	int commentAt = -1;
	{
		bool inStr = false;
		int i = 0;
		while(i < len) {
			char c = base[i];
			if(c == '"' && (i == 0 || base[i - 1] != '\\'))
				inStr = !inStr;
			if(!inStr && c == '/' && i + 1 < len && base[i + 1] == '/') {
				commentAt = i;
				break;
			}
			if(!inStr && c == '#' ) {
				/* leading preprocessor line */
				int j = 0;
				while(j < i && (base[j] == ' ' || base[j] == '\t')) j++;
				if(j == i) { commentAt = i; break; }
			}
			i++;
		}
	}
	int codeEnd = commentAt >= 0 ? commentAt : len;
	int penX = x;
	int i = 0;
	while(i < codeEnd) {
		char c = base[i];
		uint32_t cp = 0;
		int ulen = MarkdownMath::utf8Decode(base + i, cp);
		if(ulen <= 0)
			ulen = 1;
		if((unsigned char)c >= 0x80) {
			uint32_t cw = 0;
			graph_draw_unicode_font_ex(g, penX, y, cp, font(), (uint32_t)size, 0xffe2e8f0, 0, 0, &cw, NULL);
			penX += (int)cw;
			i += ulen;
			continue;
		}
		if(c == '"' || c == '\'') {
			int j = i + 1;
			while(j < codeEnd) {
				if(base[j] == c && base[j - 1] != '\\')
					break;
				j++;
			}
			int end = j < codeEnd ? j + 1 : codeEnd;
			string str(base + i, end - i);
			uint32_t tw = 0;
			for(size_t k = 0; k < str.size(); ) {
				uint32_t scp = 0;
				int sl = MarkdownMath::utf8Decode(str.c_str() + k, scp);
				if(sl <= 0) break;
				graph_draw_unicode_font_ex(g, penX, y, scp, font(), (uint32_t)size, 0xff6ee7b7, 0, 0, &tw, NULL);
				penX += (int)tw;
				k += sl;
			}
			i = end;
			continue;
		}
		if(c >= '0' && c <= '9') {
			int j = i;
			while(j < codeEnd && ((base[j] >= '0' && base[j] <= '9') || base[j] == '.' ||
					(base[j] >= 'a' && base[j] <= 'f') || (base[j] >= 'A' && base[j] <= 'F') ||
					base[j] == 'x' || base[j] == 'X'))
				j++;
			string num(base + i, j - i);
			for(size_t k = 0; k < num.size(); k++) {
				uint32_t cw = 0;
				graph_draw_unicode_font_ex(g, penX, y, (uint32_t)(unsigned char)num[k], font(),
						(uint32_t)size, 0xfffcd34d, 0, 0, &cw, NULL);
				penX += (int)cw;
			}
			i = j;
			continue;
		}
		if((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_') {
			int j = i;
			while(j < codeEnd && ((base[j] >= 'a' && base[j] <= 'z') || (base[j] >= 'A' && base[j] <= 'Z') ||
					(base[j] >= '0' && base[j] <= '9') || base[j] == '_'))
				j++;
			string word(base + i, j - i);
			uint32_t col = isCodeKeyword(word) ? 0xffc4b5fd : 0xffe2e8f0;
			for(size_t k = 0; k < word.size(); k++) {
				uint32_t cw = 0;
				graph_draw_unicode_font_ex(g, penX, y, (uint32_t)(unsigned char)word[k], font(),
						(uint32_t)size, col, 0, 0, &cw, NULL);
				penX += (int)cw;
			}
			i = j;
			continue;
		}
		/* punctuation / whitespace */
		{
			uint32_t cw = 0;
			graph_draw_unicode_font_ex(g, penX, y, (uint32_t)(unsigned char)c, font(),
					(uint32_t)size, 0xff94a3b8, 0, 0, &cw, NULL);
			penX += (int)cw;
		}
		i++;
	}
	if(commentAt >= 0)
		drawCodeRest(g, base + commentAt, penX, y, size, 0xff64748b);
}

} /* anonymous namespace */

/* ================================================================== */
/* ItemList                                                            */
/* ================================================================== */
ItemList::ItemList(): selected(-1), scrollY(0), itemHeight(30) { alpha = true; }

void ItemList::setSelected(int i, bool notify) {
	if(i < -1 || i >= (int)items.size())
		return;
	if(i == selected)
		return;
	selected = i;
	update();
	if(notify && onSelect)
		onSelect(selected);
}

void ItemList::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
	int rh = itemHeight > 6 ? itemHeight : 28;
	int total = (int)items.size() * rh + 8;
	int maxS = total - r.h;
	if(maxS < 0) maxS = 0;
	if(scrollY > maxS) scrollY = maxS;
	if(scrollY < 0) scrollY = 0;
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	int y = r.y + 4 - scrollY;
	for(size_t i = 0; i < items.size(); i++) {
		if(y + rh > r.y && y < r.y + r.h) {
			bool sel = ((int)i == selected);
			if(sel)
				fillR(g, r.x + 4, y, r.w - 16, rh - 2, 6, C_INDIGO_L);
			text(g, items[i], r.x + 12, y + (rh - 2 - m.height) / 2, 13,
					sel ? C_INDIGO_D : C_BODY, sel);
		}
		y += rh;
		if(y > r.y + r.h)
			break;
	}
	g->clip = old;
	if(maxS > 0) {
		int trackH = r.h - 12;
		int thumbH = trackH * r.h / total;
		if(thumbH < 24) thumbH = 24;
		int ty = r.y + 6 + (trackH - thumbH) * scrollY / maxS;
		fillR(g, r.x + r.w - 9, ty, 4, thumbH, 2, C_FAINT);
	}
}

bool ItemList::onMouse(xevent_t* ev) {
	int rh = itemHeight > 6 ? itemHeight : 28;
	if(ev->state == MOUSE_STATE_MOVE) {
		int b = ev->value.mouse.button;
		if(b == MOUSE_BUTTON_SCROLL_UP || b == MOUSE_BUTTON_SCROLL_DOWN) {
			int total = (int)items.size() * rh + 8;
			int maxS = total - area.h;
			if(maxS < 0) maxS = 0;
			scrollY += (b == MOUSE_BUTTON_SCROLL_UP ? -rh : rh);
			if(scrollY < 0) scrollY = 0;
			if(scrollY > maxS) scrollY = maxS;
			update();
			return true;
		}
		return Widget::onMouse(ev);
	}
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int idx = (p.y - 4 + scrollY) / rh;
		if(p.y >= 4 && idx >= 0 && idx < (int)items.size())
			setSelected(idx, true);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* Table / DataTable                                                   */
/* ================================================================== */
Table::Table(): selectedRow(-1), sortable(false), sortColumn(-1), sortAsc(true) { alpha = true; }

void Table::setColumns(const vector<string>& cols) {
	columns = cols;
	colWidths.clear();
	update();
}

void Table::addRow(const vector<string>& cells) {
	rows.push_back(cells);
	update();
}

void Table::setSelectedRow(int r, bool notify) {
	if(r < -1 || r >= (int)rows.size())
		return;
	selectedRow = r;
	update();
	(void)notify;
}

void Table::computeColumns(int width) {
	int n = (int)columns.size();
	colWidths.clear();
	if(n <= 0)
		return;
	vector<int> nat;
	for(int i = 0; i < n; i++) {
		int w = textW(columns[i], 12) + 28;
		if(sortable)
			w += 12;
		nat.push_back(w);
	}
	for(size_t r = 0; r < rows.size(); r++) {
		for(int i = 0; i < n && i < (int)rows[r].size(); i++) {
			int w = textW(rows[r][i], 12) + 28;
			if(w > nat[i])
				nat[i] = w;
		}
	}
	int total = 0;
	for(int i = 0; i < n; i++)
		total += nat[i];
	int avail = width;
	if(avail < 40) avail = 40;
	if(total <= 0) total = 1;
	int used = 0;
	for(int i = 0; i < n; i++) {
		int w = nat[i] * avail / total;
		if(w < 1) w = 1;
		colWidths.push_back(w);
		used += w;
	}
	if(used < avail && n > 0)
		colWidths[n - 1] += avail - used;
}

void Table::sortRows() {
	int n = (int)columns.size();
	if(sortColumn < 0 || sortColumn >= n)
		return;
	for(size_t i = 0; i + 1 < rows.size(); i++) {
		for(size_t j = 0; j + 1 < rows.size() - i; j++) {
			const string& a = sortColumn < (int)rows[j].size() ? rows[j][sortColumn] : string();
			const string& b = sortColumn < (int)rows[j + 1].size() ? rows[j + 1][sortColumn] : string();
			int cmp = compareCells(a, b);
			if((sortAsc && cmp > 0) || (!sortAsc && cmp < 0)) {
				vector<string> tmp = rows[j];
				rows[j] = rows[j + 1];
				rows[j + 1] = tmp;
			}
		}
	}
}

void Table::onHeaderClick(int col) {
	if(!sortable)
		return;
	if(sortColumn == col)
		sortAsc = !sortAsc;
	else {
		sortColumn = col;
		sortAsc = true;
	}
	sortRows();
	update();
	if(onSort)
		onSort(col, sortAsc);
}

void Table::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	computeColumns(r.w - 8);
	grect_t old = g->clip;
	graph_set_clip(g, r.x, r.y, r.w, r.h);
	int x0 = r.x + 4;
	int y0 = r.y + 4;
	int headerH = 32;
	int rowH = 30;
	if(r.h > headerH + 4)
		fillR(g, x0, y0, r.w - 8, headerH, 8, C_SOFT);
	MarkdownMath::Metrics hm = MarkdownMath::fontMetrics(font(), 12);
	int cx = x0;
	for(size_t i = 0; i < columns.size() && i < colWidths.size(); i++) {
		drawClippedText(g, columns[i], cx + 10, y0 + (headerH - hm.height) / 2,
				colWidths[i] - 14, 12, C_MUTED, true);
		if(sortable && (int)i == sortColumn) {
			kitDrawIcon(g, sortAsc ? IconChevronUp : IconChevronDown,
					cx + colWidths[i] - 16, y0 + (headerH - 12) / 2, 12, C_INDIGO);
		}
		cx += colWidths[i];
	}
	int y = y0 + headerH + 2;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
	for(size_t ri = 0; ri < rows.size(); ri++) {
		if(y + rowH > r.y + r.h)
			break;
		if((int)ri == selectedRow)
			fillR(g, x0, y, r.w - 8, rowH, 6, C_INDIGO_L);
		else if(ri % 2 == 1)
			fillR(g, x0, y, r.w - 8, rowH, 6, C_SOFT2);
		cx = x0;
		for(size_t c = 0; c < columns.size() && c < colWidths.size(); c++) {
			string cell;
			if(ri < rows.size() && c < rows[ri].size())
				cell = rows[ri][c];
			drawClippedText(g, cell, cx + 10, y + (rowH - m.height) / 2,
					colWidths[c] - 16, 12, C_BODY);
			cx += colWidths[c];
		}
		y += rowH;
	}
	if(rows.empty()) {
		grect_t er = { r.x, y, r.w, 36 };
		textIn(g, "No data", er, 1, 12, C_FAINT);
	}
	g->clip = old;
}

bool Table::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	computeColumns(area.w - 8);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int x0 = 4, y0 = 4, headerH = 32;
	if(p.y >= y0 && p.y < y0 + headerH) {
		int cx = x0;
		for(size_t c = 0; c < colWidths.size(); c++) {
			if(p.x >= cx && p.x < cx + colWidths[c]) {
				onHeaderClick((int)c);
				break;
			}
			cx += colWidths[c];
		}
		return true;
	}
	int row = (p.y - y0 - headerH - 2) / 30;
	if(row >= 0 && row < (int)rows.size()) {
		selectedRow = row;
		update();
		if(onRowClick)
			onRowClick(row);
	}
	return true;
}

DataTable::DataTable() { alpha = true; }
void DataTable::onHeaderClick(int col) {
	if(col < 0 || col >= (int)columns.size())
		return;
	sortColumn = col;
	sortAsc = true;
	sortRows();
	update();
	if(onSort)
		onSort(col, sortAsc);
}

/* ================================================================== */
/* TreeView                                                            */
/* ================================================================== */
static bool treeVisible(const vector<TreeNode>& nodes, int i) {
	int p = nodes[i].parent;
	int guard = 0;
	while(p >= 0 && p < (int)nodes.size() && guard < 64) {
		if(!nodes[p].expanded)
			return false;
		p = nodes[p].parent;
		guard++;
	}
	return true;
}

static bool treeHasChildren(const vector<TreeNode>& nodes, int i) {
	for(size_t k = 0; k < nodes.size(); k++)
		if(nodes[k].parent == i)
			return true;
	return false;
}

TreeView::TreeView(): selected(-1), rowHeight(26) { alpha = true; }

int TreeView::addNode(const string& label, int parent) {
	int depth = 0;
	if(parent >= 0 && parent < (int)nodes.size()) {
		depth = nodes[parent].depth + 1;
	}
	else {
		parent = -1;
	}
	TreeNode n(label, parent, true, depth);
	nodes.push_back(n);
	update();
	return (int)nodes.size() - 1;
}

void TreeView::setSelected(int i, bool notify) {
	if(i < -1 || i >= (int)nodes.size())
		return;
	if(i == selected)
		return;
	selected = i;
	update();
	if(notify && onSelect)
		onSelect(selected);
}

void TreeView::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	int rh = rowHeight > 10 ? rowHeight : 24;
	int y = r.y + 4;
	int rowIdx = 0;
	for(size_t i = 0; i < nodes.size(); i++) {
		if(!treeVisible(nodes, (int)i))
			continue;
		if(y + rh > r.y + r.h)
			break;
		const TreeNode& n = nodes[i];
		bool sel = ((int)i == selected);
		if(sel)
			fillR(g, r.x + 4, y, r.w - 8, rh - 2, 6, C_INDIGO_L);
		int baseX = r.x + 10 + n.depth * 16;
		bool hasKids = treeHasChildren(nodes, (int)i);
		if(hasKids) {
			kitDrawIcon(g, n.expanded ? IconChevronDown : IconChevronRight,
					baseX, y + (rh - 2 - 12) / 2, 12, C_MUTED);
		}
		int lx = baseX + 16;
		if(!hasKids)
			kitDrawIcon(g, IconFile, lx - 2, y + (rh - 2 - 12) / 2, 12, C_FAINT);
		text(g, n.label, lx + 14, y + (rh - 2 - m.height) / 2, 13,
				sel ? C_INDIGO_D : C_BODY, sel);
		y += rh;
		rowIdx++;
	}
	(void)rowIdx;
	g->clip = old;
}

bool TreeView::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int rh = rowHeight > 10 ? rowHeight : 24;
	int y = 4;
	for(size_t i = 0; i < nodes.size(); i++) {
		if(!treeVisible(nodes, (int)i))
			continue;
		if(p.y >= y && p.y < y + rh) {
			TreeNode& n = nodes[i];
			int baseX = 10 + n.depth * 16;
			if(treeHasChildren(nodes, (int)i) && p.x >= baseX - 4 && p.x < baseX + 18) {
				n.expanded = !n.expanded;
				update();
			}
			else {
				setSelected((int)i, true);
			}
			return true;
		}
		y += rh;
		if(y > area.h)
			break;
	}
	return true;
}

/* ================================================================== */
/* VirtualList                                                         */
/* ================================================================== */
VirtualList::VirtualList(): itemHeight(28), scrollY(0), selected(-1) { alpha = true; }

void VirtualList::setSelected(int i, bool notify) {
	if(i < -1 || i >= (int)items.size())
		return;
	if(i == selected)
		return;
	selected = i;
	update();
	if(notify && onSelect)
		onSelect(selected);
}

void VirtualList::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
	int rh = itemHeight > 6 ? itemHeight : 26;
	int total = (int)items.size() * rh;
	int maxS = total - r.h;
	if(maxS < 0) maxS = 0;
	if(scrollY > maxS) scrollY = maxS;
	if(scrollY < 0) scrollY = 0;
	if(items.empty()) {
		textIn(g, "No items", r, 1, 12, C_FAINT);
		return;
	}
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	int first = scrollY / rh;
	int skip = scrollY - first * rh;
	int y = r.y + 2 - skip;
	for(int i = first; i < (int)items.size(); i++) {
		if(y >= r.y + r.h)
			break;
		if(y + rh > r.y) {
			bool sel = (i == selected);
			if(sel)
				fillR(g, r.x + 4, y, r.w - 16, rh - 2, 6, C_INDIGO_L);
			text(g, items[i], r.x + 12, y + (rh - 2 - m.height) / 2, 13,
					sel ? C_INDIGO_D : C_BODY, sel);
		}
		y += rh;
	}
	g->clip = old;
	if(maxS > 0) {
		int trackH = r.h - 12;
		int thumbH = trackH * r.h / total;
		if(thumbH < 24) thumbH = 24;
		int ty = r.y + 6 + (trackH - thumbH) * scrollY / maxS;
		fillR(g, r.x + r.w - 9, ty, 4, thumbH, 2, C_FAINT);
	}
}

bool VirtualList::onMouse(xevent_t* ev) {
	int rh = itemHeight > 6 ? itemHeight : 26;
	if(ev->state == MOUSE_STATE_MOVE) {
		int b = ev->value.mouse.button;
		if(b == MOUSE_BUTTON_SCROLL_UP || b == MOUSE_BUTTON_SCROLL_DOWN) {
			int total = (int)items.size() * rh;
			int maxS = total - area.h;
			if(maxS < 0) maxS = 0;
			scrollY += (b == MOUSE_BUTTON_SCROLL_UP ? -rh : rh);
			if(scrollY < 0) scrollY = 0;
			if(scrollY > maxS) scrollY = maxS;
			update();
			return true;
		}
		return Widget::onMouse(ev);
	}
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int idx = (p.y + scrollY) / rh;
		if(idx >= 0 && idx < (int)items.size())
			setSelected(idx, true);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* Dock                                                                */
/* ================================================================== */
Dock::Dock(): active(-1), headerH(36) {
	setType(Container::FIXED);
}

void Dock::addPage(const string& title, Widget* page) {
	tabs.push_back(title);
	pages.push_back(page);
	if(active < 0)
		active = 0;
	if(page != NULL)
		Container::add(page);
	layout();
	update();
}

void Dock::setActive(int index, bool notify) {
	if(index < 0 || index >= (int)pages.size())
		return;
	if(index == active)
		return;
	active = index;
	layout();
	update();
	if(notify && onChange)
		onChange(active);
}

void Dock::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	int top = headerH;
	int ph = area.h - top;
	if(ph < 0) ph = 0;
	for(size_t i = 0; i < pages.size(); i++) {
		Widget* p = pages[i];
		if(p == NULL)
			continue;
		p->setVisible((int)i == active);
		p->setArea(0, top, area.w, ph);
	}
}

void Dock::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	int hh = headerH;
	int x = r.x + 6;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	for(size_t i = 0; i < tabs.size(); i++) {
		int tw = textW(tabs[i], 13) + 24;
		if(x + tw > r.x + r.w - 6)
			break;
		bool act = ((int)i == active);
		if(act)
			fillR(g, x, r.y + 6, tw, hh - 12, 8, C_INDIGO_L);
		text(g, tabs[i], x + 12, r.y + 6 + ((hh - 12) - m.height) / 2, 13,
				act ? C_INDIGO_D : C_MUTED, act);
		x += tw + 4;
	}
	graph_fill_rect(g, r.x, r.y + hh - 1, r.w, 1, C_LINE);
}

bool Dock::onEvent(xevent_t* ev) {
	if(ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.y >= 0 && p.y < headerH) {
			int x = 6;
			for(size_t i = 0; i < tabs.size(); i++) {
				int tw = textW(tabs[i], 13) + 24;
				if(p.x >= x && p.x < x + tw) {
					setActive((int)i, true);
					return true;
				}
				x += tw + 4;
			}
			return true;
		}
	}
	return Container::onEvent(ev);
}

/* ================================================================== */
/* GridLayout                                                          */
/* ================================================================== */
GridLayout::GridLayout(int columns, int gap): cols(columns > 0 ? columns : 1), gapPx(gap) {
	setType(Container::FIXED);
	alpha = true;
}

void GridLayout::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	vector<Widget*> items;
	for(Widget* wd = children; wd != NULL; wd = wd->getNext())
		if(wd->isVisible())
			items.push_back(wd);
	int n = (int)items.size();
	if(n == 0)
		return;
	int c = cols > 0 ? cols : 1;
	int rows = (n + c - 1) / c;
	int cellW = (area.w - gapPx * (c - 1)) / c;
	int cellH = (area.h - gapPx * (rows - 1)) / rows;
	if(cellW < 0) cellW = 0;
	if(cellH < 0) cellH = 0;
	for(int i = 0; i < n; i++) {
		int row = i / c;
		int col = i % c;
		items[i]->setArea(col * (cellW + gapPx), row * (cellH + gapPx), cellW, cellH);
	}
}

/* ================================================================== */
/* Carousel                                                            */
/* ================================================================== */
Carousel::Carousel(): current(0), footerH(34) {
	setType(Container::FIXED);
}

void Carousel::addPage(Widget* page) {
	if(page == NULL)
		return;
	pages.push_back(page);
	Container::add(page);
	layout();
	update();
}

void Carousel::setCurrent(int index, bool notify) {
	if(index < 0 || index >= (int)pages.size())
		return;
	if(index == current)
		return;
	current = index;
	layout();
	update();
	if(notify && onChange)
		onChange(current);
}

void Carousel::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	int ph = area.h - footerH;
	if(ph < 0) ph = 0;
	for(size_t i = 0; i < pages.size(); i++) {
		Widget* p = pages[i];
		if(p == NULL)
			continue;
		p->setVisible((int)i == current);
		p->setArea(0, 0, area.w, ph);
	}
}

void Carousel::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	int n = (int)pages.size();
	int fy = r.y + r.h - footerH;
	if(n > 0) {
		int step = 16;
		int startX = r.x + (r.w - n * step) / 2;
		for(int i = 0; i < n; i++) {
			if(i == current)
				fillR(g, startX + i * step + 1, fy + footerH / 2 - 3, 14, 6, 3, C_INDIGO);
			else
				graph_fill_circle(g, startX + i * step + 8, fy + footerH / 2, 3, 0xffcbd5e1);
		}
		if(n > 1) {
			kitDrawIcon(g, IconChevronLeft, r.x + r.w - 58, fy + (footerH - 14) / 2, 14, C_MUTED);
			kitDrawIcon(g, IconChevronRight, r.x + r.w - 26, fy + (footerH - 14) / 2, 14, C_MUTED);
		}
	}
}

bool Carousel::onEvent(xevent_t* ev) {
	if(ev->type == XEVT_MOUSE && ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.y >= area.h - footerH && area.h >= footerH) {
			int n = (int)pages.size();
			if(n > 1 && p.x >= area.w - 62 && p.x < area.w - 40) {
				setCurrent((current - 1 + n) % n, true);
				return true;
			}
			if(n > 1 && p.x >= area.w - 36 && p.x < area.w - 6) {
				setCurrent((current + 1) % n, true);
				return true;
			}
			int step = 16;
			int startX = (area.w - n * step) / 2;
			for(int i = 0; i < n; i++) {
				if(p.x >= startX + i * step && p.x < startX + (i + 1) * step) {
					setCurrent(i, true);
					break;
				}
			}
			return true;
		}
	}
	return Container::onEvent(ev);
}

/* ================================================================== */
/* Chart                                                               */
/* ================================================================== */
Chart::Chart(const string& t, int m): title(t), mode(m) { alpha = true; }

void Chart::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	int top = r.y + 12;
	if(!title.empty()) {
		text(g, title, r.x + 14, r.y + 10, 13, C_BODY, true);
		top = r.y + 36;
	}
	int left = r.x + 42;
	int right = r.x + r.w - 14;
	int bottom = r.y + r.h - 24;
	int plotW = right - left;
	int plotH = bottom - top;
	if(plotW < 12 || plotH < 12) {
		return;
	}
	float maxV = 0;
	for(size_t i = 0; i < values.size(); i++)
		if(values[i] > maxV) maxV = values[i];
	if(maxV <= 0) maxV = 1;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 10);
	for(int k = 0; k <= 4; k++) {
		int gy = top + plotH - plotH * k / 4;
		graph_fill_rect(g, left, gy, plotW, 1, k == 0 ? C_LINE : 0xfff1f5f9);
		char lb[24];
		snprintf(lb, sizeof(lb), "%.0f", (double)(maxV * k / 4));
		int lw = textW(lb, 10);
		text(g, lb, left - 8 - lw, gy - m.height / 2, 10, C_FAINT);
	}
	if(values.empty()) {
		grect_t er = { left, top, plotW, plotH };
		textIn(g, "No data", er, 1, 12, C_FAINT);
		return;
	}
	int n = (int)values.size();
	if(mode == 0) {
		int slot = plotW / n;
		int barW = slot * 3 / 5;
		if(barW < 4) barW = 4;
		for(int i = 0; i < n; i++) {
			float v = values[i];
			if(v < 0) v = 0;
			int bh = (int)(v / maxV * (plotH - 2));
			if(bh < 1) bh = 1;
			int bx = left + i * slot + (slot - barW) / 2;
			int by = top + plotH - bh;
			uint32_t col = (i % 2 == 0) ? C_INDIGO : C_SKY;
			fillR(g, bx, by, barW, bh, 3, col);
			if(i < (int)labels.size()) {
				int lw = textW(labels[i], 10);
				if(lw < slot) {
					text(g, labels[i], bx + (barW - lw) / 2, bottom + 6, 10, C_MUTED);
				}
			}
		}
	}
	else {
		int prevX = 0, prevY = 0;
		for(int i = 0; i < n; i++) {
			float v = values[i];
			if(v < 0) v = 0;
			int px = left + (n == 1 ? plotW / 2 : i * plotW / (n - 1));
			int py = top + plotH - (int)(v / maxV * (plotH - 2));
			if(i > 0)
				graph_wline(g, prevX, prevY, px, py, 2, C_INDIGO);
			prevX = px;
			prevY = py;
		}
		for(int i = 0; i < n; i++) {
			float v = values[i];
			if(v < 0) v = 0;
			int px = left + (n == 1 ? plotW / 2 : i * plotW / (n - 1));
			int py = top + plotH - (int)(v / maxV * (plotH - 2));
			graph_fill_circle(g, px, py, 4, C_INDIGO);
			graph_fill_circle(g, px, py, 2, 0xffffffff);
			if(i < (int)labels.size()) {
				int lw = textW(labels[i], 10);
				int lx = px - lw / 2;
				if(lx < left) lx = left;
				if(lx + lw > right) lx = right - lw;
				text(g, labels[i], lx, bottom + 6, 10, C_MUTED);
			}
		}
	}
}

/* ================================================================== */
/* Plot                                                                */
/* ================================================================== */
Plot::Plot(const string& t): title(t) { alpha = true; }

void Plot::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	int top = r.y + 12;
	if(!title.empty()) {
		text(g, title, r.x + 14, r.y + 10, 13, C_BODY, true);
		top = r.y + 36;
	}
	int left = r.x + 44;
	int right = r.x + r.w - 16;
	int bottom = r.y + r.h - 24;
	int plotW = right - left;
	int plotH = bottom - top;
	if(plotW < 12 || plotH < 12)
		return;
	int n = (int)xs.size();
	if(n > (int)ys.size())
		n = (int)ys.size();
	if(n < 2) {
		grect_t er = { left, top, plotW, plotH };
		textIn(g, "No data", er, 1, 12, C_FAINT);
		return;
	}
	float xmin = xs[0], xmax = xs[0], ymin = ys[0], ymax = ys[0];
	for(int i = 1; i < n; i++) {
		if(xs[i] < xmin) xmin = xs[i];
		if(xs[i] > xmax) xmax = xs[i];
		if(ys[i] < ymin) ymin = ys[i];
		if(ys[i] > ymax) ymax = ys[i];
	}
	if(xmax - xmin < 0.0001f) { xmin -= 0.5f; xmax += 0.5f; }
	if(ymax - ymin < 0.0001f) { ymin -= 0.5f; ymax += 0.5f; }
	float padY = (ymax - ymin) * 0.1f;
	ymin -= padY;
	ymax += padY;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 10);
	for(int k = 0; k <= 4; k++) {
		int gy = top + plotH - plotH * k / 4;
		graph_fill_rect(g, left, gy, plotW, 1, k == 0 ? C_LINE : 0xfff1f5f9);
		char lb[24];
		snprintf(lb, sizeof(lb), "%.1f", (double)(ymin + (ymax - ymin) * k / 4));
		int lw = textW(lb, 10);
		text(g, lb, left - 8 - lw, gy - m.height / 2, 10, C_FAINT);
	}
	int prevX = 0, prevY = 0;
	for(int i = 0; i < n; i++) {
		int px = left + (int)((xs[i] - xmin) / (xmax - xmin) * plotW);
		int py = top + plotH - (int)((ys[i] - ymin) / (ymax - ymin) * plotH);
		if(i > 0)
			graph_wline(g, prevX, prevY, px, py, 2, C_VIOLET);
		prevX = px;
		prevY = py;
	}
	for(int i = 0; i < n; i++) {
		int px = left + (int)((xs[i] - xmin) / (xmax - xmin) * plotW);
		int py = top + plotH - (int)((ys[i] - ymin) / (ymax - ymin) * plotH);
		graph_fill_circle(g, px, py, 3, C_VIOLET);
	}
}

/* ================================================================== */
/* Resizable                                                           */
/* ================================================================== */
Resizable::Resizable(Widget* a, Widget* b, bool horizontalSplit, int percent)
	: first(NULL), second(NULL), ratio(percent), horizontal(horizontalSplit), dragging(false) {
	setType(Container::FIXED);
	alpha = true;
	if(a != NULL) {
		first = a;
		Container::add(a);
	}
	if(b != NULL) {
		second = b;
		Container::add(b);
	}
}

void Resizable::setPanels(Widget* a, Widget* b) {
	if(a != NULL) {
		first = a;
		Container::add(a);
	}
	if(b != NULL) {
		second = b;
		Container::add(b);
	}
	layout();
	update();
}

void Resizable::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	int div = 6;
	if(horizontal) {
		int w1 = (area.w - div) * ratio / 100;
		if(w1 < 0) w1 = 0;
		if(first != NULL)
			first->setArea(0, 0, w1, area.h);
		if(second != NULL)
			second->setArea(w1 + div, 0, area.w - w1 - div, area.h);
	}
	else {
		int h1 = (area.h - div) * ratio / 100;
		if(h1 < 0) h1 = 0;
		if(first != NULL)
			first->setArea(0, 0, area.w, h1);
		if(second != NULL)
			second->setArea(0, h1 + div, area.w, area.h - h1 - div);
	}
}

void Resizable::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int div = 6;
	if(horizontal) {
		int splitX = r.x + (r.w - div) * ratio / 100;
		graph_fill_rect(g, splitX, r.y, div, r.h, C_SOFT);
		graph_fill_rect(g, splitX, r.y, 1, r.h, C_LINE);
		graph_fill_rect(g, splitX + div - 1, r.y, 1, r.h, C_LINE);
		int hy = r.y + r.h / 2 - 14;
		fillR(g, splitX + 2, hy, 2, 28, 1, C_FAINT);
	}
	else {
		int splitY = r.y + (r.h - div) * ratio / 100;
		graph_fill_rect(g, r.x, splitY, r.w, div, C_SOFT);
		graph_fill_rect(g, r.x, splitY, r.w, 1, C_LINE);
		graph_fill_rect(g, r.x, splitY + div - 1, r.w, 1, C_LINE);
		int hx = r.x + r.w / 2 - 14;
		fillR(g, hx, splitY + 2, 28, 2, 1, C_FAINT);
	}
}

bool Resizable::onEvent(xevent_t* ev) {
	if(ev->type == XEVT_MOUSE) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int div = 6;
		if(ev->state == MOUSE_STATE_DOWN) {
			bool near = false;
			if(horizontal) {
				int splitX = (area.w - div) * ratio / 100;
				near = (p.x >= splitX - 4 && p.x <= splitX + div + 4);
			}
			else {
				int splitY = (area.h - div) * ratio / 100;
				near = (p.y >= splitY - 4 && p.y <= splitY + div + 4);
			}
			if(near) {
				dragging = true;
				RootWidget* root = getRoot();
				if(root != NULL)
					root->drag(this);
				return true;
			}
		}
		else if(dragging && ev->state == MOUSE_STATE_DRAG) {
			int rp = ratio;
			if(horizontal) {
				if(area.w - div > 0)
					rp = p.x * 100 / (area.w - div);
			}
			else {
				if(area.h - div > 0)
					rp = p.y * 100 / (area.h - div);
			}
			ratio = clampI((int)rp, 10, 90);
			layout();
			update();
			return true;
		}
		else if(dragging && (ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK)) {
			dragging = false;
			return true;
		}
	}
	return Container::onEvent(ev);
}

/* ================================================================== */
/* Message / MessageScroller                                           */
/* ================================================================== */
Message::Message(const string& n, const string& t, const string& body, bool o)
	: name(n), timeText(t), text(body), own(o) { alpha = true; }

void Message::setData(const MessageData& d) {
	name = d.name;
	timeText = d.time;
	text = d.text;
	own = d.own;
	update();
}

void Message::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	MessageData d(name, timeText, text, own);
	drawMessageBox(g, d, r.x, r.y, r.w);
}

MessageScroller::MessageScroller(): scrollY(0), contentH(0) { alpha = true; }

void MessageScroller::scrollToEnd() {
	if(area.w > 0) {
		int width = area.w - 24;
		int total = 8;
		for(size_t i = 0; i < messages.size(); i++) {
			int bw = 0, bh = 0, th = 0;
			vector<string> lines;
			layoutMessageBox(messages[i], width, bw, bh, lines, th);
			total += th;
		}
		contentH = total;
	}
	int maxS = contentH - area.h;
	if(maxS < 0) maxS = 0;
	scrollY = maxS;
	update();
}

void MessageScroller::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SOFT2);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	int width = r.w - 24;
	if(width < 60)
		width = 60;
	/* compute total content height */
	int total = 8;
	for(size_t i = 0; i < messages.size(); i++) {
		int bw = 0, bh = 0, th = 0;
		vector<string> lines;
		layoutMessageBox(messages[i], width, bw, bh, lines, th);
		total += th;
	}
	contentH = total;
	int maxS = contentH - r.h;
	if(maxS < 0) maxS = 0;
	if(scrollY > maxS) scrollY = maxS;
	if(scrollY < 0) scrollY = 0;
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	int y = r.y + 8 - scrollY;
	for(size_t i = 0; i < messages.size(); i++) {
		int th = drawMessageBox(g, messages[i], r.x + 12, y, width);
		y += th;
	}
	if(messages.empty()) {
		grect_t er = { r.x, r.y, r.w, r.h };
		textIn(g, "No messages", er, 1, 12, C_FAINT);
	}
	g->clip = old;
	if(maxS > 0) {
		int trackH = r.h - 12;
		int thumbH = trackH * r.h / total;
		if(thumbH < 24) thumbH = 24;
		int ty = r.y + 6 + (trackH - thumbH) * scrollY / maxS;
		fillR(g, r.x + r.w - 9, ty, 4, thumbH, 2, C_FAINT);
	}
}

bool MessageScroller::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_MOVE) {
		int b = ev->value.mouse.button;
		if(b == MOUSE_BUTTON_SCROLL_UP || b == MOUSE_BUTTON_SCROLL_DOWN) {
			int maxS = contentH - area.h;
			if(maxS < 0) maxS = 0;
			scrollY += (b == MOUSE_BUTTON_SCROLL_UP ? -48 : 48);
			if(scrollY < 0) scrollY = 0;
			if(scrollY > maxS) scrollY = maxS;
			update();
			return true;
		}
		return Widget::onMouse(ev);
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* Notification                                                        */
/* ================================================================== */
Notification::Notification(const string& t, const string& b, KitAlertVariant v)
	: title(t), body(b), variant(v) { alpha = true; }

void Notification::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground) {
		fillR(g, r.x + 1, r.y + 2, r.w, r.h, 12, 0xffe2e8f0);
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	}
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	uint32_t fg, bg, accent;
	KitIcon ic;
	variantColors(variant, fg, bg, accent, ic);
	fillR(g, r.x, r.y + 8, 4, r.h - 16, 2, accent);
	int cy = r.y + 24;
	graph_fill_circle(g, r.x + 28, cy, 14, bg);
	kitDrawIcon(g, ic, r.x + 28 - 8, cy - 8, 16, accent);
	MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), 13);
	text(g, title, r.x + 50, r.y + 12, 13, C_TEXT, true);
	int ty = r.y + 12 + tm.height + 4;
	if(!body.empty()) {
		int maxW = r.w - 50 - 34;
		if(maxW > 40) {
			vector<string> lines;
			wrapTextLines(body, 12, maxW, lines);
			MarkdownMath::Metrics bm = MarkdownMath::fontMetrics(font(), 12);
			for(size_t i = 0; i < lines.size(); i++) {
				if(ty + bm.height > r.y + r.h - 6)
					break;
				text(g, lines[i], r.x + 50, ty, 12, C_MUTED);
				ty += bm.height + 3;
			}
		}
	}
	kitDrawIcon(g, IconClose, r.x + r.w - 24, r.y + 12, 12, C_FAINT);
}

bool Notification::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(p.x >= area.w - 32 && p.y < 34) {
			if(onDismiss)
				onDismiss();
		}
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* DialogBox / AlertDialogBox                                          */
/* ================================================================== */
DialogBox::DialogBox(const string& t, const string& m)
	: title(t), message(m), confirmText("Confirm"), cancelText("Cancel"),
	  showCancel(false), host(NULL) {
	alpha = false;
	visible = false;
}

DialogBox::~DialogBox() {
	if(host != NULL) {
		host->removeOverlay(this);
		host = NULL;
	}
}

void DialogBox::setButtons(const string& confirm, const string& cancel) {
	confirmText = confirm;
	cancelText = cancel;
	showCancel = !cancel.empty();
	update();
}

void DialogBox::open(RootWidget* root) {
	if(root == NULL || host != NULL)
		return;
	host = root;
	grect_t ra = root->getRootArea(false);
	setArea(0, 0, ra.w, ra.h);
	root->addOverlay(this);
	show();
	root->focus(this);
	root->markFull();
}

void DialogBox::closeDialog() {
	RootWidget* h = host;
	host = NULL;
	if(h != NULL) {
		h->removeOverlay(this);
		h->focus(NULL);
		h->markFull();
	}
	hide();
}

void DialogBox::close() {
	closeDialog();
}

void DialogBox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	drawDialogCard(g, r, title, message, confirmText, cancelText, showCancel,
			icon(), C_INDIGO, C_INDIGO_L);
}

bool DialogBox::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		grect_t rr = { 0, 0, area.w, area.h };
		DialogGeom gm = dialogGeom(rr, title, message, confirmText, cancelText,
				showCancel, icon() != IconNone);
		if(p.x >= gm.confirmX && p.x < gm.confirmX + gm.confirmW &&
				p.y >= gm.confirmY && p.y < gm.confirmY + gm.confirmH) {
			std::function<void()> cb = onConfirm;
			closeDialog();
			if(cb)
				cb();
			return true;
		}
		if(showCancel && p.x >= gm.cancelX && p.x < gm.cancelX + gm.cancelW &&
				p.y >= gm.cancelY && p.y < gm.cancelY + gm.cancelH) {
			std::function<void()> cb = onCancel;
			closeDialog();
			if(cb)
				cb();
			return true;
		}
		/* click on backdrop dismisses like cancel */
		bool inCard = (p.x >= gm.cardX && p.x < gm.cardX + gm.cardW &&
				p.y >= gm.cardY && p.y < gm.cardY + gm.cardH);
		if(!inCard) {
			std::function<void()> cb = onCancel;
			closeDialog();
			if(cb)
				cb();
		}
	}
	return true;
}

bool DialogBox::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return true;
	if(ev->value.im.value == KEY_ESC) {
		std::function<void()> cb = onCancel;
		closeDialog();
		if(cb)
			cb();
	}
	return true;
}

AlertDialogBox::AlertDialogBox(const string& t, const string& m, KitAlertVariant v)
	: DialogBox(t, m), variant(v) {}

void AlertDialogBox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	uint32_t fg, bg, accent;
	KitIcon ic;
	variantColors(variant, fg, bg, accent, ic);
	drawDialogCard(g, r, title, message, confirmText, cancelText, showCancel,
			ic, accent, bg);
}

/* ================================================================== */
/* Sheet                                                               */
/* ================================================================== */
Sheet::Sheet(const string& t, const string& m): title(t), message(m), openFlag(false), host(NULL) {
	alpha = false;
	visible = false;
}

Sheet::~Sheet() {
	if(host != NULL) {
		host->removeOverlay(this);
		host = NULL;
	}
}

void Sheet::open(RootWidget* root) {
	if(root == NULL || host != NULL)
		return;
	host = root;
	openFlag = true;
	grect_t ra = root->getRootArea(false);
	setArea(0, 0, ra.w, ra.h);
	root->addOverlay(this);
	show();
	root->focus(this);
	root->markFull();
}

void Sheet::closeSheet() {
	RootWidget* h = host;
	if(h == NULL)
		return;
	host = NULL;
	openFlag = false;
	h->removeOverlay(this);
	h->focus(NULL);
	h->markFull();
	hide();
	std::function<void()> cb = onClose;
	if(cb)
		cb();
}

void Sheet::close() {
	RootWidget* h = host;
	host = NULL;
	openFlag = false;
	if(h != NULL) {
		h->removeOverlay(this);
		h->focus(NULL);
		h->markFull();
	}
	hide();
}

void Sheet::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	drawDim(g, r);
	int pw = r.w * 42 / 100;
	if(pw > 380) pw = 380;
	if(pw < 220) pw = r.w - 20 < 220 ? r.w : 220;
	int px = r.x + r.w - pw;
	fillR(g, px, r.y, pw, r.h, 14, C_SURFACE);
	graph_fill_rect(g, px, r.y, 14, r.h, C_SURFACE);
	graph_fill_rect(g, px, r.y, 1, r.h, C_LINE);
	text(g, title, px + 18, r.y + 18, 16, C_TEXT, true);
	kitDrawIcon(g, IconClose, px + pw - 30, r.y + 22, 14, C_MUTED);
	int y = r.y + 50;
	if(!message.empty()) {
		vector<string> lines;
		wrapTextLines(message, 13, pw - 36, lines);
		MarkdownMath::Metrics bm = MarkdownMath::fontMetrics(font(), 13);
		for(size_t i = 0; i < lines.size(); i++) {
			if(y + bm.height > r.y + r.h - 12)
				break;
			text(g, lines[i], px + 18, y, 13, C_MUTED);
			y += bm.height + 4;
		}
	}
}

bool Sheet::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		int pw = area.w * 42 / 100;
		if(pw > 380) pw = 380;
		if(pw < 220) pw = area.w - 20 < 220 ? area.w : 220;
		int px = area.w - pw;
		if(p.x < px)
			closeSheet();
		else if(p.x >= area.w - 34 && p.y < 44)
			closeSheet();
		return true;
	}
	return true;
}

bool Sheet::onIM(xevent_t* ev) {
	if(ev->state == XIM_STATE_PRESS && ev->value.im.value == KEY_ESC)
		closeSheet();
	return true;
}

/* ================================================================== */
/* MenuList                                                            */
/* ================================================================== */
MenuList::MenuList(): hover(-1) { alpha = true; }

void MenuList::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground) {
		fillR(g, r.x + 1, r.y + 2, r.w, r.h, 10, 0xffe2e8f0);
		fillR(g, r.x, r.y, r.w, r.h, 10, C_SURFACE);
	}
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	int rh = 30;
	for(size_t i = 0; i < items.size(); i++) {
		int y = r.y + 4 + (int)i * rh;
		if(y + rh > r.y + r.h)
			break;
		bool hov = ((int)i == hover);
		if(hov)
			fillR(g, r.x + 4, y, r.w - 8, rh - 2, 6, C_SOFT);
		text(g, items[i], r.x + 12, y + (rh - 2 - m.height) / 2, 13,
				hov ? C_TEXT : C_BODY, hov);
	}
	g->clip = old;
}

bool MenuList::onMouse(xevent_t* ev) {
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int rh = 30;
	int idx = (p.y - 4) / rh;
	if(idx < 0 || idx >= (int)items.size())
		idx = -1;
	if(ev->state == MOUSE_STATE_MOVE) {
		if(idx != hover) {
			hover = idx;
			update();
		}
		return true;
	}
	if(ev->state == MOUSE_STATE_CLICK) {
		if(idx >= 0 && onPick)
			onPick(idx);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* DropdownButton                                                      */
/* ================================================================== */
DropdownButton::DropdownButton(const string& text): label(text) { alpha = true; }

void DropdownButton::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_INDIGO);
	uint32_t fg = styleTextColor(s, 0xffffffff);
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 13;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	text(g, label, r.x + 14, r.y + (r.h - m.height) / 2, fs, fg, true);
	kitDrawIcon(g, IconChevronDown, r.x + r.w - 24, r.y + (r.h - 14) / 2, 14, fg);
}

bool DropdownButton::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		static std::vector<std::pair<Widget*, ChoiceController*> > holders;
		ChoiceController* ctrl = NULL;
		for(size_t i = 0; i < holders.size(); i++)
			if(holders[i].first == this) ctrl = holders[i].second;
		if(ctrl == NULL) {
			ctrl = new ChoiceController(this);
			holders.push_back(std::make_pair((Widget*)this, ctrl));
		}
		ctrl->open(items, -1, false,
			[this](int idx) {
				if(onPick)
					onPick(idx);
			},
			[this]() { update(); });
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* CommandPalette                                                      */
/* ================================================================== */
static string lowString(const string& s) {
	string o = s;
	for(size_t i = 0; i < o.size(); i++)
		if(o[i] >= 'A' && o[i] <= 'Z')
			o[i] = (char)(o[i] - 'A' + 'a');
	return o;
}

CommandPalette::CommandPalette(): highlight(0), focusedFlag(false) { alpha = true; }

static void paletteFilter(const vector<string>& commands, const string& query, vector<int>& out) {
	out.clear();
	string q = lowString(query);
	for(size_t i = 0; i < commands.size(); i++) {
		if(q.empty() || lowString(commands[i]).find(q) != string::npos)
			out.push_back((int)i);
	}
}

void CommandPalette::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground) {
		fillR(g, r.x + 2, r.y + 4, r.w, r.h, 14, 0xffe2e8f0);
		fillR(g, r.x, r.y, r.w, r.h, 14, C_SURFACE);
	}
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 14, 1, focusedFlag ? C_INDIGO : C_LINE);
	int searchH = 42;
	kitDrawIcon(g, IconSearch, r.x + 14, r.y + (searchH - 16) / 2, 16, C_FAINT);
	MarkdownMath::Metrics sm = MarkdownMath::fontMetrics(font(), 14);
	if(query.empty())
		text(g, "Type a command...", r.x + 40, r.y + (searchH - sm.height) / 2, 14, C_FAINT);
	else
		drawClippedText(g, query, r.x + 40, r.y + (searchH - sm.height) / 2,
				r.w - 56, 14, C_BODY);
	graph_fill_rect(g, r.x + 1, r.y + searchH, r.w - 2, 1, C_LINE);
	vector<int> filtered;
	paletteFilter(commands, query, filtered);
	int rh = 32;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	int maxRows = (r.h - searchH - 8) / rh;
	if(maxRows < 1) maxRows = 1;
	if(highlight >= (int)filtered.size())
		highlight = filtered.empty() ? 0 : (int)filtered.size() - 1;
	if(highlight < 0)
		highlight = 0;
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 2, r.y + searchH + 2, r.w - 4, r.h - searchH - 4);
	for(int i = 0; i < (int)filtered.size() && i < maxRows; i++) {
		int y = r.y + searchH + 6 + i * rh;
		bool sel = (i == highlight);
		if(sel)
			fillR(g, r.x + 6, y, r.w - 12, rh - 2, 8, C_INDIGO_L);
		text(g, commands[filtered[i]], r.x + 16, y + (rh - 2 - m.height) / 2, 13,
				sel ? C_INDIGO_D : C_BODY, sel);
		if(sel)
			kitDrawIcon(g, IconChevronRight, r.x + r.w - 24, y + (rh - 2 - 12) / 2, 12, C_INDIGO);
	}
	if(filtered.empty()) {
		grect_t er = { r.x, r.y + searchH + 6, r.w, 40 };
		textIn(g, "No commands found", er, 1, 12, C_FAINT);
	}
	g->clip = old;
}

bool CommandPalette::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	if(p.y < 42) {
		RootWidget* root = getRoot();
		if(root != NULL)
			root->focus(this);
		focusedFlag = true;
		update();
		return true;
	}
	vector<int> filtered;
	paletteFilter(commands, query, filtered);
	int rh = 32;
	int row = (p.y - 42 - 6) / rh;
	if(row >= 0 && row < (int)filtered.size()) {
		highlight = row;
		update();
		if(onRun)
			onRun(filtered[row]);
	}
	return true;
}

bool CommandPalette::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t k = ev->value.im.value;
	vector<int> filtered;
	paletteFilter(commands, query, filtered);
	if(k == KEY_BACKSPACE || k == 8) {
		if(!query.empty()) {
			query.erase(query.size() - 1);
			highlight = 0;
			update();
		}
		return true;
	}
	if(k == KEY_DOWN) {
		if(!filtered.empty()) {
			highlight++;
			if(highlight >= (int)filtered.size()) highlight = (int)filtered.size() - 1;
			update();
		}
		return true;
	}
	if(k == KEY_UP) {
		if(!filtered.empty()) {
			highlight--;
			if(highlight < 0) highlight = 0;
			update();
		}
		return true;
	}
	if(k == KEY_ENTER) {
		if(!filtered.empty() && highlight >= 0 && highlight < (int)filtered.size()) {
			if(onRun)
				onRun(filtered[highlight]);
		}
		return true;
	}
	if(k >= 32 && k < 127) {
		query += (char)k;
		highlight = 0;
		update();
		return true;
	}
	return false;
}

/* ================================================================== */
/* Popover / HoverCard / Tooltip                                       */
/* ================================================================== */
static void drawPopoverCard(graph_t* g, const grect_t& r, const string& title,
		const string& text2, uint32_t bg, uint32_t border, uint32_t accent) {
	fillR(g, r.x + 1, r.y + 2, r.w, r.h, 12, 0xffe2e8f0);
	fillR(g, r.x, r.y, r.w, r.h, 12, bg);
	strokeR(g, r.x, r.y, r.w, r.h, 12, 1, border);
	int y = r.y + 10;
	if(!title.empty()) {
		text(g, title, r.x + 12, y, 13, accent, true);
		MarkdownMath::Metrics tm = MarkdownMath::fontMetrics(font(), 13);
		y += tm.height + 5;
	}
	if(!text2.empty()) {
		int maxW = r.w - 24;
		if(maxW < 40) maxW = 40;
		vector<string> lines;
		wrapTextLines(text2, 12, maxW, lines);
		MarkdownMath::Metrics bm = MarkdownMath::fontMetrics(font(), 12);
		grect_t old = g->clip;
		graph_set_clip(g, r.x + 2, r.y + 2, r.w - 4, r.h - 4);
		for(size_t i = 0; i < lines.size(); i++) {
			if(y + bm.height > r.y + r.h - 4)
				break;
			text(g, lines[i], r.x + 12, y, 12, C_MUTED);
			y += bm.height + 3;
		}
		g->clip = old;
	}
}

Popover::Popover(const string& t, const string& b): title(t), text(b) { alpha = true; }
void Popover::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, false);
		return;
	}
	drawPopoverCard(g, r, title, text, C_SURFACE, C_LINE, C_TEXT);
}

void HoverCard::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	drawPopoverCard(g, r, title, text, 0xffffffff, 0xffc7d2fe, C_INDIGO_D);
}

Tooltip::Tooltip(const string& t): text(t) { alpha = true; }
void Tooltip::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else
		fillR(g, r.x, r.y, r.w, r.h, 6, 0xff0f172a);
	int fs = 11;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int tw = textW(text, fs);
	int tx = r.x + (r.w - tw) / 2;
	if(tx < r.x + 4) tx = r.x + 4;
	Kit::text(g, text, tx, r.y + (r.h - m.height) / 2, fs, 0xfff8fafc);
}

/* ================================================================== */
/* FocusTrap                                                           */
/* ================================================================== */
FocusTrap::FocusTrap(): focusedIndex(0) { alpha = true; }

static bool focusWithin(Widget* focused, Container* trap) {
	Widget* wd = focused;
	int guard = 0;
	while(wd != NULL && guard < 128) {
		if(wd == (Widget*)trap)
			return true;
		wd = wd->getFather();
		guard++;
	}
	return false;
}

bool FocusTrap::onEvent(xevent_t* ev) {
	if(ev->type == XEVT_IM && ev->state == XIM_STATE_PRESS && ev->value.im.value == KEY_TAB) {
		RootWidget* root = getRoot();
		if(root == NULL)
			return true;
		Widget* cur = root->getFocused();
		if(cur != NULL && !focusWithin(cur, this))
			return Container::onEvent(ev);
		vector<Widget*> items;
		for(Widget* wd = children; wd != NULL; wd = wd->getNext())
			if(wd->isVisible())
				items.push_back(wd);
		if(!items.empty()) {
			focusedIndex = (focusedIndex + 1) % (int)items.size();
			root->focus(items[focusedIndex]);
		}
		return true;
	}
	return Container::onEvent(ev);
}

/* ================================================================== */
/* ThemeSwitcher                                                       */
/* ================================================================== */
ThemeSwitcher::ThemeSwitcher(const string& text): label(text) { alpha = true; }

void ThemeSwitcher::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	RootWidget* root = getRoot();
	bool dark = root != NULL ? root->isStyleDark() : false;
	const Style* s = computedStyle();
	uint32_t fg = styleTextColor(s, C_BODY);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	text(g, label, r.x + 4, r.y + (r.h - m.height) / 2, 13, fg, true);
	int sw = 42, sh = 24;
	if(r.w > 90) {
		drawSwitchTrack(g, r.x + r.w - sw - 4, r.y + (r.h - sh) / 2, sw, sh, dark);
	}
	kitDrawIcon(g, dark ? IconStar : IconEye, r.x + 8 + textW(label, 13) + 8,
			r.y + (r.h - 14) / 2, 14, C_FAINT);
}

bool ThemeSwitcher::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		RootWidget* root = getRoot();
		if(root != NULL) {
			bool dark = !root->isStyleDark();
			root->setStyleTheme(dark);
			update();
			if(onChange)
				onChange(dark);
		}
		return true;
	}
	return Widget::onMouse(ev);
}

/* ================================================================== */
/* Editor                                                              */
/* ================================================================== */
Editor::Editor(const string& lang): language(lang), scrollY(0) { alpha = true; }

void Editor::setText(const string& code) {
	lines.clear();
	colors.clear();
	scrollY = 0;
	size_t start = 0;
	for(size_t i = 0; i <= code.size(); i++) {
		if(i == code.size() || code[i] == '\n') {
			lines.push_back(code.substr(start, i - start));
			start = i + 1;
		}
	}
	if(lines.empty())
		lines.push_back(string());
	update();
}

void Editor::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else
		fillR(g, r.x, r.y, r.w, r.h, 12, 0xff0f172a);
	int headerH = 28;
	if(r.h > headerH) {
		fillR(g, r.x, r.y, r.w, headerH, 12, 0xff1e293b);
		graph_fill_rect(g, r.x, r.y + headerH - 10, r.w, 10, 0xff1e293b);
		graph_fill_circle(g, r.x + 14, r.y + 14, 4, 0xfff87171);
		graph_fill_circle(g, r.x + 28, r.y + 14, 4, 0xfffbbf24);
		graph_fill_circle(g, r.x + 42, r.y + 14, 4, 0xff34d399);
		if(!language.empty()) {
			int lw = textW(language, 11);
			text(g, language, r.x + r.w - 12 - lw, r.y + 8, 11, 0xff94a3b8);
		}
	}
	int fs = 12;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int lineH = m.height + 4;
	int viewY = r.y + headerH;
	int viewH = r.h - headerH;
	if(viewH <= 0)
		return;
	int totalH = (int)lines.size() * lineH + 8;
	int maxS = totalH - viewH;
	if(maxS < 0) maxS = 0;
	if(scrollY > maxS) scrollY = maxS;
	if(scrollY < 0) scrollY = 0;
	int gutterW = 44;
	grect_t old = g->clip;
	graph_set_clip(g, r.x + 1, viewY, r.w - 2, viewH);
	int y = viewY + 4 - scrollY;
	for(size_t i = 0; i < lines.size(); i++) {
		if(y + lineH > viewY && y < viewY + viewH) {
			char num[16];
			snprintf(num, sizeof(num), "%d", (int)i + 1);
			int nw = textW(num, 11);
			text(g, num, r.x + gutterW - 10 - nw, y + 1, 11, 0xff475569);
			drawCodeLine(g, lines[i], r.x + gutterW, y + (lineH - m.height) / 2, fs);
		}
		y += lineH;
	}
	g->clip = old;
	if(maxS > 0) {
		int trackH = viewH - 8;
		int thumbH = trackH * viewH / totalH;
		if(thumbH < 24) thumbH = 24;
		int ty = viewY + 4 + (trackH - thumbH) * scrollY / maxS;
		fillR(g, r.x + r.w - 8, ty, 4, thumbH, 2, 0xff475569);
	}
}

bool Editor::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_MOVE) {
		int b = ev->value.mouse.button;
		if(b == MOUSE_BUTTON_SCROLL_UP || b == MOUSE_BUTTON_SCROLL_DOWN) {
			int fs = 12;
			MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
			int lineH = m.height + 4;
			int viewH = area.h - 28;
			int totalH = (int)lines.size() * lineH + 8;
			int maxS = totalH - viewH;
			if(maxS < 0) maxS = 0;
			scrollY += (b == MOUSE_BUTTON_SCROLL_UP ? -lineH * 3 : lineH * 3);
			if(scrollY < 0) scrollY = 0;
			if(scrollY > maxS) scrollY = maxS;
			update();
			return true;
		}
	}
	return Widget::onMouse(ev);
}

} /* namespace Ewok */
