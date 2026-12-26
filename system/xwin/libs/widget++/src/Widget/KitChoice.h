#ifndef WIDGET_KIT_CHOICE_HH
#define WIDGET_KIT_CHOICE_HH

#include "KitInternal.h"

using namespace std;

namespace Ewok {
namespace Kit {

class ChoiceController;

/* Floating single-choice popup list (Tailwind dropdown card). */
class ChoicePopup: public Widget {
public:
	ChoiceController* ctrl;
	std::vector<std::string> items;
	std::vector<int> filtered;
	int selected;
	int hover;
	bool searchable;
	std::string query;
	int scrollY;
	std::function<void(int)> onPick;
	std::function<void()> onClose;

	ChoicePopup(ChoiceController* c): ctrl(c), selected(-1), hover(-1), searchable(false), scrollY(0) {
		alpha = true;
	}
	void setItems(const std::vector<std::string>& its, int sel) {
		items = its;
		selected = sel;
		query.clear();
		scrollY = 0;
		rebuild();
		hover = -1;
	}
	std::string lowOf(const std::string& s) const {
		std::string o = s;
		for(size_t i = 0; i < o.size(); i++)
			if(o[i] >= 'A' && o[i] <= 'Z') o[i] = (char)(o[i] - 'A' + 'a');
		return o;
	}
	void rebuild() {
		filtered.clear();
		std::string q = lowOf(query);
		for(size_t i = 0; i < items.size(); i++) {
			if(q.empty()) {
				filtered.push_back((int)i);
				continue;
			}
			if(lowOf(items[i]).find(q) != std::string::npos)
				filtered.push_back((int)i);
		}
		if(hover >= (int)filtered.size())
			hover = (int)filtered.size() - 1;
	}
	int rowH() const { return 28; }
	int headerH() const { return searchable ? 34 : 0; }
	int drawnCount() const {
		if(area.h <= headerH()) return 0;
		int n = (area.h - headerH() - 8) / rowH();
		if(n < 1) n = 1;
		if(n > (int)filtered.size()) n = (int)filtered.size();
		return n;
	}
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
		fillR(g, r.x, r.y, r.w, r.h, 10, 0xffffffff);
		strokeR(g, r.x, r.y, r.w, r.h, 10, 1, C_LINE);
		int y = r.y + 4;
		if(searchable) {
			fillR(g, r.x + 6, y, r.w - 12, 26, 6, C_SOFT);
			MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
			text(g, query.empty() ? "Search..." : query, r.x + 12,
					y + (26 - m.height) / 2, 12, query.empty() ? C_FAINT : C_BODY);
			y += 34;
		}
		int rh = rowH();
		int visible = drawnCount();
		grect_t old = g->clip;
		graph_set_clip(g, r.x + 4, r.y + headerH() + 2, r.w - 8, r.h - headerH() - 4);
		for(int i = 0; i < visible; i++) {
			int fi = i + scrollY / rh;
			if(fi < 0 || fi >= (int)filtered.size())
				break;
			int idx = filtered[fi];
			int ry = r.y + headerH() + 4 + i * rh;
			bool hov = (fi == hover);
			bool sel = (idx == selected);
			if(hov)
				fillR(g, r.x + 6, ry, r.w - 12, rh - 2, 6, C_SOFT);
			else if(sel)
				fillR(g, r.x + 6, ry, r.w - 12, rh - 2, 6, C_INDIGO_L);
			MarkdownMath::Metrics m = MarkdownMath::fontMetrics(font(), 12);
			text(g, items[idx], r.x + 14, ry + (rh - 2 - m.height) / 2, 12,
					sel ? C_INDIGO_D : C_BODY, sel);
			if(sel)
				kitDrawIcon(g, IconCheck, r.x + r.w - 24, ry + 7, 14, C_INDIGO);
		}
		g->clip = old;
	}
	int itemAt(int localY) const {
		int y = localY - headerH() - 4;
		if(y < 0) return -1;
		int fi = scrollY / rowH() + y / rowH();
		if(fi >= 0 && fi < (int)filtered.size())
			return filtered[fi];
		return -1;
	}
	void pick(int idx) {
		std::function<void(int)> cb = onPick;
		std::function<void()> cc = onClose;
		if(cc) cc();
		if(cb) cb(idx);
	}
	bool onMouse(xevent_t* ev) override {
		gpos_t p = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		if(ev->state == MOUSE_STATE_MOVE) {
			if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP) {
				scrollY -= rowH();
				if(scrollY < 0) scrollY = 0;
				update();
				return true;
			}
			if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) {
				int maxS = (int)filtered.size() * rowH() - (area.h - headerH() - 8);
				if(maxS < 0) maxS = 0;
				scrollY += rowH();
				if(scrollY > maxS) scrollY = maxS;
				update();
				return true;
			}
			int y = p.y - headerH() - 4;
			if(y >= 0) {
				int fi = scrollY / rowH() + y / rowH();
				if(fi != hover) {
					hover = fi;
					update();
				}
			}
			return true;
		}
		if(ev->state == MOUSE_STATE_CLICK) {
			if(searchable && p.y < headerH()) {
				if(RootWidget* root = getRoot())
					root->focus(this);
				return true;
			}
			int idx = itemAt(p.y);
			if(idx >= 0)
				pick(idx);
			return true;
		}
		return Widget::onMouse(ev);
	}
	bool onIM(xevent_t* ev) override {
		if(ev->state != XIM_STATE_PRESS)
			return false;
		uint32_t k = ev->value.im.value;
		if(searchable) {
			if(k == 127 || k == 8) {
				if(!query.empty()) {
					query.erase(query.size() - 1);
					rebuild();
					update();
				}
				return true;
			}
			if(k == 13) {
				if(!filtered.empty()) {
					int fi = hover >= 0 ? hover : 0;
					pick(filtered[fi]);
				}
				return true;
			}
			if(k == 5 || k == 24) { /* up/down */
				if(!filtered.empty()) {
					if(hover < 0) hover = 0;
					else hover += (k == 24 ? 1 : -1);
					if(hover < 0) hover = 0;
					if(hover >= (int)filtered.size()) hover = (int)filtered.size() - 1;
					update();
				}
				return true;
			}
			if(k >= 32 && k < 127) {
				query += (char)k;
				rebuild();
				hover = filtered.empty() ? -1 : 0;
				update();
				return true;
			}
		}
		return false;
	}
};

class ChoiceCatcher: public Widget {
public:
	ChoiceController* ctrl;
	ChoiceCatcher(ChoiceController* c): ctrl(c) { alpha = true; }
	bool onMouse(xevent_t* ev) override;
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override { }
};

class ChoiceController {
public:
	Widget* owner;
	ChoicePopup* popup;
	ChoiceCatcher* catcher;
	std::function<void(int)> onPick;
	std::function<void()> onClose;
	ChoiceController(Widget* o): owner(o), popup(NULL), catcher(NULL) {}
	~ChoiceController() {
		if(catcher != NULL) {
			if(catcher->getFather() != NULL)
				catcher->getFather()->removeOverlay(catcher);
			delete catcher;
		}
		if(popup != NULL) {
			if(popup->getFather() != NULL)
				popup->getFather()->removeOverlay(popup);
			delete popup;
		}
	}
	void ensure() {
		if(popup != NULL)
			return;
		Container* root = owner->getRootContainer();
		if(root == NULL)
			return;
		catcher = new ChoiceCatcher(this);
		popup = new ChoicePopup(this);
		root->addOverlay(catcher);
		root->addOverlay(popup);
		catcher->hide();
		popup->hide();
	}
	bool isOpen() const { return popup != NULL && popup->isVisible(); }
	void open(const std::vector<std::string>& items, int selected, bool searchable,
			const std::function<void(int)>& pick, const std::function<void()>& closeCb) {
		RootWidget* root = owner->getRoot();
		if(root == NULL)
			return;
		ensure();
		if(popup == NULL)
			return;
		onPick = pick;
		onClose = closeCb;
		popup->onPick = pick;
		popup->onClose = [this]() { close(); };
		popup->searchable = searchable;
		popup->setItems(items, selected);
		int rowH = popup->rowH();
		int headerH = searchable ? 34 : 0;
		int want = headerH + (int)items.size() * rowH + 10;
		if(want > 220) want = 220;
		if(want < headerH + rowH + 6) want = headerH + rowH + 6;
		grect_t wa = root->getRootArea(false);
		grect_t oa = owner->getRootArea(false);
		gpos_t rp = owner->getRootContainer() != NULL ? owner->getRootContainer()->getRootPos() : gpos_t{0, 0};
		int px = oa.x - rp.x;
		int pyBelow = oa.y - rp.y + oa.h + 4;
		int below = wa.y + wa.h - (oa.y + oa.h) - 6;
		int ph = want;
		int py = pyBelow;
		if(ph > below) {
			int above = oa.y - wa.y - 6;
			if(above > below) {
				ph = want > above ? above : want;
				py = oa.y - rp.y - ph - 4;
			}
			else if(below > headerH + rowH + 6) {
				ph = below;
			}
		}
		int pw = oa.w > 180 ? oa.w : 180;
		if(pw > wa.w - 8) pw = wa.w - 8;
		popup->setArea(px, py, pw, ph);
		catcher->setArea(0, 0, wa.w, wa.h);
		catcher->show();
		popup->show();
		if(searchable)
			root->focus(popup);
		owner->update();
	}
	void close() {
		if(popup != NULL) {
			popup->hide();
			if(catcher != NULL)
				catcher->hide();
			if(owner != NULL)
				owner->update();
		}
		std::function<void()> cb = onClose;
		if(cb)
			cb();
	}
};

inline bool ChoiceCatcher::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_DOWN || ev->state == MOUSE_STATE_CLICK) {
		if(ctrl != NULL)
			ctrl->close();
		return true;
	}
	return true;
}

} /* namespace Kit */
} /* namespace Ewok */

#endif
