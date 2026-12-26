/* KitForm.cc -- EWUI Kit form components for Widget++ */
#include "KitInternal.h"
#include "KitChoice.h"

using namespace std;
using namespace Ewok::Kit;

namespace Ewok {

/* ------------------------------------------------------------------ */
/* Textarea                                                            */
/* ------------------------------------------------------------------ */
Textarea::Textarea(const string& initial, const string& ph)
	: content(initial), placeholder(ph), focusedFlag(false) { alpha = true; }
void Textarea::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 8, 1,
				focused() ? C_INDIGO : C_LINE);
	int padX = 10, padY = 8;
	int fs = (s != NULL && s->fontSize > 0) ? s->fontSize : 13;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), fs);
	int lineH = m.height + 4;
	int availW = r.w - padX * 2;
	int x = 0, y = 0;
	grect_t old = g->clip;
	graph_set_clip(g, r.x, r.y, r.w, r.h);
	if(content.empty() && !placeholder.empty()) {
		text(g, placeholder, r.x + padX, r.y + padY, fs, C_FAINT);
	}
	else {
		uint32_t col = styleTextColor(s, C_BODY);
		const char* p = content.c_str();
		while(*p != 0) {
			uint32_t cp = 0;
			int len = MarkdownMath::utf8Decode(p, cp);
			if(len <= 0)
				break;
			if(cp == '\n') {
				x = 0;
				y += lineH;
				p += len;
				continue;
			}
			uint32_t cw = 0;
			font_char_size(cp, font(), (uint32_t)fs, &cw, NULL);
			if(x + (int)cw > availW) {
				x = 0;
				y += lineH;
			}
			if(y + lineH > r.h - padY * 2)
				break;
			graph_draw_unicode_font_ex(g, r.x + padX + x, r.y + padY + y, cp,
					font(), (uint32_t)fs, col, 0, 0, &cw, NULL);
			x += (int)cw;
			p += len;
		}
		if(focusedFlag) {
			graph_fill_rect(g, r.x + padX + x, r.y + padY + y, 1, m.height, C_INDIGO);
		}
	}
	g->clip = old;
}
bool Textarea::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		focusedFlag = true;
		update();
		return true;
	}
	return Widget::onMouse(ev);
}
bool Textarea::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t k = ev->value.im.value;
	if(k == 127 || k == 8) {
		if(!content.empty()) {
			/* erase last utf8 char */
			size_t i = content.size() - 1;
			while(i > 0 && ((unsigned char)content[i] & 0xC0) == 0x80)
				i--;
			content.erase(i);
			update();
			if(onChange) onChange(content);
		}
		return true;
	}
	if(k == 13) {
		content += '\n';
		update();
		if(onChange) onChange(content);
		return true;
	}
	if(k >= 32 && k < 127) {
		content += (char)k;
		update();
		if(onChange) onChange(content);
		return true;
	}
	return false;
}

/* ------------------------------------------------------------------ */
/* InputGroup                                                          */
/* ------------------------------------------------------------------ */
InputGroup::InputGroup(const string& placeholder) {
	setType(Container::HORIZONTAL);
	alpha = true;
	setClass("flex flex-row w-full h-10 rounded-lg border border-slate-300 bg-white overflow-hidden");
	prefixLabel = new Label("");
	prefixLabel->setClass("h-full px-3 bg-slate-100 text-slate-500 text-sm");
	prefixLabel->hide();
	Container::add(prefixLabel);
	edit = new EditLine();
	edit->setPlaceholder(placeholder);
	edit->setClass("flex-1 h-full px-3 bg-white text-slate-800 text-sm");
	Container::add(edit);
	suffixLabel = new Label("");
	suffixLabel->setClass("h-full px-3 bg-slate-100 text-slate-500 text-sm");
	suffixLabel->hide();
	Container::add(suffixLabel);
}
void InputGroup::setPrefix(const string& text) {
	prefixLabel->setLabel(text);
	if(text.empty()) prefixLabel->hide(); else prefixLabel->show();
	layout();
	update();
}
void InputGroup::setSuffix(const string& text) {
	suffixLabel->setLabel(text);
	if(text.empty()) suffixLabel->hide(); else suffixLabel->show();
	layout();
	update();
}

/* ------------------------------------------------------------------ */
/* Select                                                              */
/* ------------------------------------------------------------------ */
Select::Select(const string& ph): selected(-1), placeholder(ph) { alpha = true; }
void Select::setOptions(const vector<string>& opts) {
	options = opts;
	if(selected >= (int)options.size())
		selected = -1;
	update();
}
void Select::setSelected(int index, bool notify) {
	if(index < -1 || index >= (int)options.size())
		return;
	if(index == selected)
		return;
	selected = index;
	update();
	if(notify && onChange)
		onChange(selected);
}
const string& Select::getSelectedText() const {
	static const string empty;
	if(selected < 0 || selected >= (int)options.size())
		return empty;
	return options[selected];
}
void Select::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 8, 1, C_LINE);
	bool has = selected >= 0 && selected < (int)options.size();
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	text(g, has ? options[selected] : placeholder, r.x + 12,
			r.y + (r.h - m.height) / 2, 13, has ? C_BODY : C_FAINT);
	kitDrawIcon(g, IconChevronDown, r.x + r.w - 24, r.y + (r.h - 14) / 2, 14, C_MUTED);
}
bool Select::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		/* persistent overlay controller lives in static map keyed by this */
		struct Holder { ChoiceController* ctrl; };
		/* Use a function-local static map to own controllers */
		static std::vector<std::pair<Widget*, ChoiceController*> > holders;
		ChoiceController* ctrl = NULL;
		for(size_t i = 0; i < holders.size(); i++)
			if(holders[i].first == this) ctrl = holders[i].second;
		if(ctrl == NULL) {
			ctrl = new ChoiceController(this);
			holders.push_back(std::make_pair((Widget*)this, ctrl));
		}
		ctrl->open(options, selected, false,
			[this, ctrl](int idx) {
				selected = idx;
				update();
				if(onChange) onChange(idx);
			},
			[this]() { update(); });
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
/* Combobox                                                            */
/* ------------------------------------------------------------------ */
Combobox::Combobox(const string& ph): placeholder(ph) { alpha = true; }
void Combobox::setOptions(const vector<string>& opts) {
	options = opts;
	update();
}
void Combobox::setValue(const string& v, bool notify) {
	value = v;
	update();
	if(notify && onChange)
		onChange(value);
}
void Combobox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 8, 1, C_LINE);
	kitDrawIcon(g, IconSearch, r.x + 9, r.y + (r.h - 14) / 2, 14, C_FAINT);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	text(g, value.empty() ? placeholder : value, r.x + 30,
			r.y + (r.h - m.height) / 2, 13, value.empty() ? C_FAINT : C_BODY);
	kitDrawIcon(g, IconChevronDown, r.x + r.w - 24, r.y + (r.h - 14) / 2, 14, C_MUTED);
}
bool Combobox::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		static std::vector<std::pair<Widget*, ChoiceController*> > holders;
		ChoiceController* ctrl = NULL;
		for(size_t i = 0; i < holders.size(); i++)
			if(holders[i].first == this) ctrl = holders[i].second;
		if(ctrl == NULL) {
			ctrl = new ChoiceController(this);
			holders.push_back(std::make_pair((Widget*)this, ctrl));
		}
		int sel = -1;
		for(size_t i = 0; i < options.size(); i++)
			if(options[i] == value) sel = (int)i;
		ctrl->open(options, sel, true,
			[this](int idx) {
				if(idx >= 0 && idx < (int)options.size()) {
					value = options[idx];
					update();
					if(onChange) onChange(value);
				}
			},
			[this]() { update(); });
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
/* Calendar                                                            */
/* ------------------------------------------------------------------ */
int Calendar::daysInMonth(int y, int m) {
	static const int days[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if(m < 1 || m > 12)
		return 30;
	if(m == 2) {
		bool leap = (y % 4 == 0 && y % 100 != 0) || (y % 400 == 0);
		return leap ? 29 : 28;
	}
	return days[m - 1];
}
int Calendar::weekdayOf(int y, int m, int d) {
	/* Zeller's congruence, 0 = Sunday */
	if(m < 3) {
		m += 12;
		y -= 1;
	}
	int k = y % 100;
	int j = y / 100;
	int h = (d + (13 * (m + 1)) / 5 + k + k / 4 + j / 4 + 5 * j) % 7;
	/* h: 0 = Saturday, 1 = Sunday, ... 6 = Friday */
	return (h + 6) % 7;
}
Calendar::Calendar(int y, int m, int d): year(y), month(m), day(d) { alpha = true; }
void Calendar::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	static const char* monthNames[12] = { "January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December" };
	char hdr[32];
	int m = month;
	if(m < 1) { m = 12; year--; }
	if(m > 12) { m = 1; year++; }
	snprintf(hdr, sizeof(hdr), "%s %d", monthNames[m - 1], year);
	MarkdownMath::Metrics hm = MarkdownMath::fontMetrics(font(), 13);
	text(g, hdr, r.x + 12, r.y + 9, 13, C_BODY, true);
	kitDrawIcon(g, IconChevronLeft, r.x + r.w - 46, r.y + 9, 14, C_MUTED);
	kitDrawIcon(g, IconChevronRight, r.x + r.w - 24, r.y + 9, 14, C_MUTED);
	int pad = 8;
	int cellW = (r.w - pad * 2) / 7;
	int y0 = r.y + 34;
	static const char* wd[7] = { "Su", "Mo", "Tu", "We", "Th", "Fr", "Sa" };
	for(int i = 0; i < 7; i++) {
		int tw = textW(wd[i], 10);
		text(g, wd[i], r.x + pad + i * cellW + (cellW - tw) / 2, y0, 10, C_FAINT, true);
	}
	int first = weekdayOf(year, m, 1);
	int total = daysInMonth(year, m);
	int cellH = (r.h - 34 - pad - 14) / 6;
	if(cellH > 26) cellH = 26;
	if(cellH < 14) cellH = 14;
	for(int d = 1; d <= total; d++) {
		int idx = first + d - 1;
		int row = idx / 7;
		int col = idx % 7;
		int cx = r.x + pad + col * cellW;
		int cy = y0 + 14 + row * cellH;
		if(cy + cellH > r.y + r.h - 2)
			break;
		bool sel = (d == day);
		if(sel)
			fillR(g, cx + (cellW - 22) / 2, cy + (cellH - 22) / 2, 22, 22, 11, C_INDIGO);
		char buf[8];
		snprintf(buf, sizeof(buf), "%d", d);
		int tw = textW(buf, 11);
		MarkdownMath::Metrics dm = MarkdownMath::fontMetrics(font(), 11);
		text(g, buf, cx + (cellW - tw) / 2, cy + (cellH - dm.height) / 2, 11,
				sel ? 0xffffffff : C_BODY, sel);
	}
}
bool Calendar::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	if(p.y < 30 && p.y >= 4) {
		if(p.x >= area.w - 50 && p.x < area.w - 30) {
			month--;
			if(month < 1) { month = 12; year--; }
			update();
			return true;
		}
		if(p.x >= area.w - 30) {
			month++;
			if(month > 12) { month = 1; year++; }
			update();
			return true;
		}
	}
	int pad = 8;
	int cellW = (area.w - pad * 2) / 7;
	int y0 = 34;
	int cellH = (area.h - 34 - pad - 14) / 6;
	if(cellH > 26) cellH = 26;
	if(p.y >= y0 + 14) {
		int col = (p.x - pad) / cellW;
		int row = (p.y - y0 - 14) / cellH;
		if(col < 0 || col > 6 || row < 0 || row > 5)
			return true;
		int first = weekdayOf(year, month, 1);
		int d = row * 7 + col - first + 1;
		if(d >= 1 && d <= daysInMonth(year, month)) {
			day = d;
			update();
			if(onSelect)
				onSelect(year, month, day);
		}
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* DatePicker                                                          */
/* ------------------------------------------------------------------ */
namespace {

class DateCatcher: public Widget {
public:
	std::function<void()> onDismiss;
	DateCatcher() { alpha = true; }
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override { }
	bool onMouse(xevent_t* ev) override {
		if(ev->state == MOUSE_STATE_DOWN || ev->state == MOUSE_STATE_CLICK) {
			if(onDismiss)
				onDismiss();
		}
		return true;
	}
};

} /* anonymous namespace */

DatePicker::DatePicker(int y, int m, int d): year(y), month(m), day(d) { alpha = true; }
void DatePicker::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 8, 1, C_LINE);
	char buf[32];
	snprintf(buf, sizeof(buf), "%04d-%02d-%02d", year, month, day);
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	text(g, buf, r.x + 12, r.y + (r.h - m.height) / 2, 13, C_BODY);
	kitDrawIcon(g, IconCalendar, r.x + r.w - 24, r.y + (r.h - 14) / 2, 14, C_MUTED);
}
bool DatePicker::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		RootWidget* root = getRoot();
		if(root == NULL)
			return true;
		/* lazily create a calendar overlay owned by a persistent holder */
		struct DateHolder {
			DatePicker* owner;
			Calendar* cal;
			Widget* catcher;
			DateHolder(DatePicker* o): owner(o), cal(NULL), catcher(NULL) {}
		};
		static std::vector<DateHolder*> holders;
		DateHolder* h = NULL;
		for(size_t i = 0; i < holders.size(); i++)
			if(holders[i]->owner == this) h = holders[i];
		if(h == NULL) {
			h = new DateHolder(this);
			h->cal = new Calendar(year, month, day);
			h->cal->setClass("bg-white rounded-xl border border-slate-200 shadow");
			DateCatcher* dc = new DateCatcher();
			dc->onDismiss = [h]() {
				if(h->cal != NULL) h->cal->hide();
				if(h->catcher != NULL) h->catcher->hide();
			};
			h->catcher = dc;
			holders.push_back(h);
		}
		if(h->cal == NULL || h->cal->getFather() == NULL) {
			Container* rc = getRootContainer();
			if(rc == NULL) return true;
			h->cal->setOnSelect([this, h](int y, int m, int d) {
				year = y; month = m; day = d;
				update();
				if(h->cal != NULL) h->cal->hide();
				if(h->catcher != NULL) h->catcher->hide();
				if(onChange) onChange(year, month, day);
			});
			h->cal->fix(260, 220);
			rc->addOverlay(h->catcher);
			h->catcher->setArea(0, 0, rc->getRootArea(false).w, rc->getRootArea(false).h);
			h->catcher->hide();
			rc->addOverlay(h->cal);
			h->cal->hide();
		}
		grect_t ra = root->getRootArea(false);
		grect_t oa = getRootArea(false);
		gpos_t rp = getRootContainer()->getRootPos();
		int px = oa.x - rp.x;
		int py = oa.y - rp.y + oa.h + 4;
		if(py + 220 > ra.h)
			py = oa.y - rp.y - 224;
		if(py < 0) py = 0;
		if(px + 260 > ra.w) px = ra.w - 264;
		if(px < 0) px = 0;
		h->cal->setArea(px, py, 260, 220);
		h->cal->setDate(year, month, day);
		h->catcher->show();
		h->cal->show();
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
/* TimeField                                                           */
/* ------------------------------------------------------------------ */
TimeField::TimeField(int h, int m, int s): hour(h), minute(m), second(s) { alpha = true; }
void TimeField::changed() { if(onChange) onChange(hour, minute, second); }
void TimeField::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 8, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 8, 1, C_LINE);
	int vals[3] = { hour, minute, second };
	int boxW = (r.w - 28) / 3;
	if(boxW > 62) boxW = 62;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 15);
	for(int i = 0; i < 3; i++) {
		int bx = r.x + 8 + i * (boxW + 8);
		fillR(g, bx, r.y + 6, boxW, r.h - 12, 6, C_SOFT);
		char buf[8];
		snprintf(buf, sizeof(buf), "%02d", vals[i]);
		int tw = textW(buf, 15);
		text(g, buf, bx + (boxW - tw) / 2, r.y + (r.h - m.height) / 2, 15, C_BODY, true);
		if(i < 2) {
			graph_fill_circle(g, bx + boxW + 4, r.y + r.h / 2 - 3, 1, C_FAINT);
			graph_fill_circle(g, bx + boxW + 4, r.y + r.h / 2 + 3, 1, C_FAINT);
		}
	}
}
bool TimeField::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int boxW = (area.w - 28) / 3;
	if(boxW > 62) boxW = 62;
	for(int i = 0; i < 3; i++) {
		int bx = 8 + i * (boxW + 8);
		if(p.x >= bx && p.x < bx + boxW) {
			bool up = p.y < area.h / 2;
			int dir = up ? 1 : -1;
			if(i == 0) hour = (hour + dir + 24) % 24;
			else if(i == 1) minute = (minute + dir + 60) % 60;
			else second = (second + dir + 60) % 60;
			update();
			changed();
			return true;
		}
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* ColorPicker                                                         */
/* ------------------------------------------------------------------ */
ColorPicker::ColorPicker(): selected(0) {
	colors.push_back(0xff6366f1); colors.push_back(0xff8b5cf6); colors.push_back(0xffec4899);
	colors.push_back(0xfff43f5e); colors.push_back(0xfff59e0b); colors.push_back(0xff10b981);
	colors.push_back(0xff14b8a6); colors.push_back(0xff0ea5e9); colors.push_back(0xff2563eb);
	colors.push_back(0xff64748b); colors.push_back(0xff1e293b); colors.push_back(0xffffffff);
}
void ColorPicker::setColors(const vector<uint32_t>& cs) {
	colors = cs;
	if(selected >= (int)colors.size())
		selected = 0;
	update();
}
void ColorPicker::setSelected(int index, bool notify) {
	if(index < 0 || index >= (int)colors.size())
		return;
	selected = index;
	update();
	if(notify && onChange)
		onChange(colors[selected]);
}
uint32_t ColorPicker::getColor() const {
	if(selected >= 0 && selected < (int)colors.size())
		return colors[selected];
	return 0;
}
void ColorPicker::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	int gap = 8;
	int sw = 26;
	int cols = (r.w - 8 + gap) / (sw + gap);
	if(cols < 1) cols = 1;
	for(size_t i = 0; i < colors.size(); i++) {
		int row = (int)i / cols;
		int col = (int)i % cols;
		int x = r.x + 4 + col * (sw + gap);
		int y = r.y + 4 + row * (sw + gap);
		if(y + sw > r.y + r.h)
			break;
		fillR(g, x, y, sw, sw, 8, colors[i]);
		if(colors[i] == 0xffffffff)
			strokeR(g, x, y, sw, sw, 8, 1, C_LINE);
		if((int)i == selected)
			strokeR(g, x - 2, y - 2, sw + 4, sw + 4, 10, 2, C_INDIGO);
	}
}
bool ColorPicker::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int gap = 8, sw = 26;
	int cols = (area.w - 8 + gap) / (sw + gap);
	if(cols < 1) cols = 1;
	int col = (p.x - 4) / (sw + gap);
	int row = (p.y - 4) / (sw + gap);
	if(col >= 0 && col < cols && row >= 0) {
		int idx = row * cols + col;
		if(idx >= 0 && idx < (int)colors.size())
			setSelected(idx, true);
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* Form / FormItem                                                     */
/* ------------------------------------------------------------------ */
Form::Form() {
	setType(Container::VERTICAL);
	alpha = true;
	setClass("flex flex-col gap-4 w-full");
}
FormItem::FormItem(const string& label, const string& description) {
	setType(Container::VERTICAL);
	alpha = true;
	setClass("flex flex-col gap-1 w-full");
	caption = new Label(label);
	caption->setClass("h-5 text-left text-sm font-semibold text-slate-700");
	Container::add(caption);
	controlHost = new Container();
	controlHost->setType(Container::VERTICAL);
	controlHost->setClass("w-full");
	Container::add(controlHost);
	hint = new Label(description);
	hint->setClass("h-4 text-left text-xs text-slate-500");
	if(description.empty())
		hint->hide();
	Container::add(hint);
}
void FormItem::setLabel(const string& t) { caption->setLabel(t); layout(); update(); }
void FormItem::setDescription(const string& t) {
	hint->setLabel(t);
	if(t.empty()) hint->hide(); else hint->show();
	layout();
	update();
}
void FormItem::setControl(Widget* control) {
	controlHost->clear();
	if(control != NULL)
		controlHost->add(control);
	layout();
	update();
}

/* ------------------------------------------------------------------ */
/* SpeechButton                                                        */
/* ------------------------------------------------------------------ */
SpeechButton::SpeechButton(const string& text): recording(false), seconds(0), label(text) { alpha = true; }
void SpeechButton::doTimer(uint32_t fps, uint32_t steps) {
	if(recording) {
		seconds++;
		update();
	}
	Widget::doTimer(fps, steps);
}
void SpeechButton::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background :
			(recording ? C_ROSE : C_INDIGO);
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 10, bg);
	kitDrawIcon(g, IconMic, r.x + 14, r.y + (r.h - 16) / 2, 16, 0xffffffff);
	char rbuf[40];
	snprintf(rbuf, sizeof(rbuf), "Recording %ds", seconds);
	string txt = recording ? string(rbuf) : label;
	MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
	text(g, txt, r.x + 38, r.y + (r.h - m.height) / 2, 13, 0xffffffff, true);
}
bool SpeechButton::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		recording = !recording;
		if(recording) seconds = 0;
		update();
		if(onStateChange) onStateChange(recording);
		return true;
	}
	return Widget::onMouse(ev);
}

/* ------------------------------------------------------------------ */
/* Settings                                                            */
/* ------------------------------------------------------------------ */
Settings::Settings() { alpha = true; }
void Settings::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	grect_t old = g->clip;
	graph_set_clip(g, r.x, r.y, r.w, r.h);
	int y = r.y;
	int rowH = 56;
	for(size_t i = 0; i < rows.size(); i++) {
		const SettingsRow& row = rows[i];
		if(y + rowH > r.y + r.h)
			break;
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 13);
		text(g, row.title, r.x + 14, y + 10, 13, C_BODY, true);
		text(g, row.description, r.x + 14, y + 29, 11, C_MUTED);
		if(row.kind == 0) {
			drawSwitchTrack(g, r.x + r.w - 54, y + (rowH - 24) / 2, 42, 24, row.on);
		}
		else if(row.kind == 1) {
			int vw = textW(row.value, 12);
			text(g, row.value, r.x + r.w - 28 - vw, y + (rowH - m.height) / 2, 12, C_MUTED);
			kitDrawIcon(g, IconChevronRight, r.x + r.w - 22, y + (rowH - 12) / 2, 12, C_FAINT);
		}
		else {
			kitDrawIcon(g, IconChevronRight, r.x + r.w - 22, y + (rowH - 12) / 2, 12, C_FAINT);
		}
		if(i + 1 < rows.size())
			graph_fill_rect(g, r.x + 14, y + rowH - 1, r.w - 28, 1, C_LINE);
		y += rowH;
	}
	g->clip = old;
}
bool Settings::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int idx = p.y / 56;
	if(idx < 0 || idx >= (int)rows.size())
		return true;
	SettingsRow& row = rows[idx];
	if(row.kind == 0) {
		row.on = !row.on;
		update();
		if(onToggle) onToggle(idx, row.on);
	}
	else {
		if(onActivate) onActivate(idx);
	}
	return true;
}

/* ------------------------------------------------------------------ */
/* Questionnaire                                                       */
/* ------------------------------------------------------------------ */
Questionnaire::Questionnaire(): current(0) { alpha = true; }
void Questionnaire::addQuestion(const string& title, const vector<string>& options) {
	questions.push_back(Question(title, options));
	answers.push_back(-1);
	update();
}
void Questionnaire::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	if(s == NULL || !s->hasBackground)
		fillR(g, r.x, r.y, r.w, r.h, 12, C_SURFACE);
	if(s == NULL || s->borderWidth <= 0)
		strokeR(g, r.x, r.y, r.w, r.h, 12, 1, C_LINE);
	if(questions.empty()) {
		textIn(g, "No questions", r, 1, 12, C_MUTED);
		return;
	}
	int idx = current;
	if(idx < 0) idx = 0;
	if(idx >= (int)questions.size()) idx = (int)questions.size() - 1;
	const Question& q = questions[idx];
	char prog[32];
	snprintf(prog, sizeof(prog), "Question %d of %d", idx + 1, (int)questions.size());
	text(g, prog, r.x + 16, r.y + 12, 11, C_INDIGO, true);
	/* progress bar */
	int barW = r.w - 32;
	fillR(g, r.x + 16, r.y + 30, barW, 4, 2, C_LINE);
	int filled = barW * (idx + 1) / (int)questions.size();
	if(filled >= 4)
		fillR(g, r.x + 16, r.y + 30, filled, 4, 2, C_INDIGO);
	text(g, q.title, r.x + 16, r.y + 44, 15, C_BODY, true);
	int y = r.y + 76;
	for(size_t i = 0; i < q.options.size(); i++) {
		if(y + 36 > r.y + r.h - 4)
			break;
		bool sel = answers[idx] == (int)i;
		fillR(g, r.x + 16, y, r.w - 32, 32, 8, sel ? C_INDIGO_L : C_SOFT2);
		strokeR(g, r.x + 16, y, r.w - 32, 32, 8, 1, sel ? C_INDIGO : C_LINE);
		graph_arc(g, r.x + 32, y + 16, 7, 1, 0, 360, sel ? C_INDIGO : C_FAINT);
		if(sel)
			graph_fill_circle(g, r.x + 32, y + 16, 3, C_INDIGO);
		MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
		text(g, q.options[i], r.x + 48, y + (32 - m.height) / 2, 12, C_BODY, sel);
		y += 40;
	}
}
bool Questionnaire::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	if(questions.empty())
		return true;
	gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	int idx = current;
	if(idx < 0) idx = 0;
	if(idx >= (int)questions.size()) idx = (int)questions.size() - 1;
	const Question& q = questions[idx];
	int y = 76;
	for(size_t i = 0; i < q.options.size(); i++) {
		if(p.y >= y && p.y < y + 32) {
			answers[idx] = (int)i;
			if(idx + 1 < (int)questions.size()) {
				current = idx + 1;
				update();
			}
			else {
				update();
				if(onComplete) onComplete(answers);
			}
			return true;
		}
		y += 40;
	}
	return true;
}

} /* namespace Ewok */
