#include <Widget/Pagination.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
#include <stdio.h>
using namespace Ewok;

Pagination::Pagination(int count, int value) : page(value), pages(count), siblings(1) {
	if(pages < 1) pages = 1;
	if(page < 1) page = 1;
	if(page > pages) page = pages;
	alpha = true;
}

void Pagination::setPages(int count) {
	if(count < 1) count = 1;
	pages = count;
	if(page > pages) page = pages;
	update();
}

void Pagination::setPage(int value, bool notify) {
	if(value < 1) value = 1;
	if(value > pages) value = pages;
	bool changed = (page != value);
	page = value;
	if(changed && notify && onChange)
		onChange(page);
	update();
}

void Pagination::buildItems(std::vector<Item>& out) const {
	Item prev = {"<", page - 1, false};
	out.push_back(prev);
	int first = 1, last = pages;
	int slots = siblings * 2 + 5;
	if(pages > slots) {
		if(page <= siblings + 3) {
			last = slots - 2;
		}
		else if(page >= pages - siblings - 2) {
			first = pages - (slots - 3);
		}
		else {
			first = page - siblings - 1;
			last = page + siblings + 1;
		}
	}
	int current = 1;
	if(first > 1) {
		Item p = {"1", 1, false};
		out.push_back(p);
		if(first > 2) { Item g = {"...", 0, true}; out.push_back(g); }
		current = first;
	}
	for(int i = current; i <= last; i++) {
		char buf[16];
		snprintf(buf, sizeof(buf), "%d", i);
		Item it = {buf, i, false};
		out.push_back(it);
	}
	if(last < pages) {
		if(last < pages - 1) { Item g = {"...", 0, true}; out.push_back(g); }
		char buf[16];
		snprintf(buf, sizeof(buf), "%d", pages);
		Item it = {buf, pages, false};
		out.push_back(it);
	}
	Item next = {">", page + 1, false};
	out.push_back(next);
}

bool Pagination::onMouse(xevent_t* ev) {
	if(ev->state != MOUSE_STATE_CLICK)
		return Widget::onMouse(ev);
	if(RootWidget* root = getRoot())
		root->focus(this);
	std::vector<Item> items;
	buildItems(items);
	gpos_t pos = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
	const Style* s = computedStyle();
	int left = ControlUtil::insetLeft(s), right = ControlUtil::insetRight(s);
	int x0 = left, w = area.w - left - right;
	int gap = 4;
	int n = (int)items.size();
	if(n <= 0 || w <= 0)
		return true;
	int bw = (w - gap * (n - 1)) / n;
	for(int i = 0; i < n; i++) {
		int bx = x0 + i * (bw + gap);
		if(pos.x >= bx && pos.x < bx + bw) {
			if(!items[i].gap && !(items[i].target < 1))
				setPage(items[i].target, true);
			return true;
		}
	}
	return true;
}

bool Pagination::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_LEFT) {
		setPage(page - 1, true);
		return true;
	}
	if(v == KEY_RIGHT) {
		setPage(page + 1, true);
		return true;
	}
	if(v == KEY_HOME) {
		setPage(1, true);
		return true;
	}
	if(v == KEY_END) {
		setPage(pages, true);
		return true;
	}
	return false;
}

void Pagination::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	std::vector<Item> items;
	buildItems(items);
	int left = ControlUtil::insetLeft(s), right = ControlUtil::insetRight(s);
	int top = ControlUtil::insetTop(s), bottom = ControlUtil::insetBottom(s);
	int x0 = r.x + left;
	int w = r.w - left - right;
	int h = r.h - top - bottom;
	int n = (int)items.size();
	if(w <= 0 || h <= 0 || n <= 0)
		return;
	int gap = 4;
	int bw = (w - gap * (n - 1)) / n;
	RootWidget* root = getRoot();
	uint32_t accent = root != NULL ? root->styleTheme()->accent : 0xff0a84ff;
	uint32_t onAccent = root != NULL ? root->styleTheme()->onAccent : 0xffffffff;
	uint32_t ink = (s != NULL && s->hasColor) ? s->color : 0xff475569;
	if(s != NULL && s->opacity >= 0 && s->opacity < 100)
		ink = ControlUtil::withOpacity(ink, s->opacity);
	uint32_t edge = (s != NULL && s->hasBorderColor) ? s->borderColor : 0xffcbd5e1;
	int radius = (s != NULL && s->radius > 0) ? s->radius : 6;
	for(int i = 0; i < n; i++) {
		int bx = x0 + i * (bw + gap);
		bool selected = items[i].target == page && !items[i].gap;
		bool enabled = !items[i].gap && items[i].target >= 1 && items[i].target <= pages &&
			items[i].target != page;
		Style tmp{}; if(s != NULL) tmp = *s;
		tmp.hasColor = true;
		tmp.color = selected ? onAccent : ink;
		tmp.opacity = 100;
		if(selected)
			ControlUtil::fillRound(g, bx, r.y + top, bw, h, radius, accent);
		else if(enabled)
			ControlUtil::contourRound(g, bx, r.y + top, bw, h, radius, 1, edge);
		if(items[i].gap) {
			tmp.color = 0xff94a3b8;
		}
		grect_t tr = {bx, r.y + top, bw, h};
		ControlUtil::drawText(g, theme, tr, items[i].text.c_str(), &tmp,
				FONT_ALIGN_CENTER, disabled || !enabled);
	}
}
