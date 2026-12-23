#include <WidgetEx/ComboBox.h>
#include <Widget/Container.h>
#include <Widget/RootWidget.h>
#include <Widget/List.h>
#include <x++/X.h>
#include <ewoksys/keydef.h>
#include <ewoksys/basic_math.h>

namespace Ewok {

/* ---------------- document-family palette ----------------
   The control sits on content surfaces (cards, panes), so it draws from
   the doc color family like the setup PaneButton: a lifted paper panel,
   hairline rim, doc ink. Mixing window bgColor here would jar against
   docBGColor on light-sidebar/dark-content themes. */

static uint32_t mixc(uint32_t a, uint32_t b, int pct) {
	if(pct < 0) pct = 0;
	if(pct > 100) pct = 100;
	uint32_t r = (color_r(a)*pct + color_r(b)*(100-pct)) / 100;
	uint32_t g = (color_g(a)*pct + color_g(b)*(100-pct)) / 100;
	uint32_t bl = (color_b(a)*pct + color_b(b)*(100-pct)) / 100;
	return argb(0xff, r, g, bl);
}

static uint32_t comboPaper(XTheme* t) {
	uint32_t bg = t->basic.docBGColor;
	int lum = (color_r(bg)*299 + color_g(bg)*587 + color_b(bg)*114) / 1000;
	int pct = (lum < 128) ? 9 : 62;
	return mixc(0xffffffff, bg, pct);
}

static uint32_t comboHair(XTheme* t) {
	return mixc(t->basic.docFGColor, t->basic.docBGColor, 20);
}

static void comboCheck(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color) {
	int32_t lw = X::hidpiSize(1);
	if(size/7 > lw)
		lw = size/7;
	graph_wline(g, cx-size*35/100, cy, cx-size*8/100, cy+size*26/100, lw, color);
	graph_wline(g, cx-size*8/100, cy+size*26/100, cx+size*38/100, cy-size*28/100, lw, color);
}

/* ---------------- popup list ----------------
   A List overlay with its own thin scrollbar: wheel/drag/keys come from
   List, the thumb is draggable here. Alpha so the container never wipes
   a window-colored rect under the rounded corners on partial updates. */

class ComboPopup: public List {
	ComboBox* box;
	bool sbDragging;
	int32_t sbGrabOff;
	int32_t touchId;
	int32_t touchLastY;
	bool touchMoved;

	int32_t contentH() { return (int32_t)(itemNum * itemSize); }
	bool scrollable() { return itemSize > 0 && contentH() > area.h; }

	/* scrollbar geometry in widget-local coordinates */
	grect_t sbTrack() {
		grect_t t = {area.w - X::hidpiSize(8), X::hidpiSize(6),
				X::hidpiSize(4), area.h - X::hidpiSize(12)};
		return t;
	}

	grect_t sbThumb() {
		grect_t t = sbTrack();
		grect_t th = {t.x, t.y, t.w, t.h};
		if(!scrollable())
			return th;
		int32_t ch = contentH();
		th.h = (int32_t)((int64_t)t.h * area.h / ch);
		if(th.h < X::hidpiSize(18))
			th.h = X::hidpiSize(18);
		if(th.h > t.h)
			th.h = t.h;
		int32_t travel = t.h - th.h;
		int32_t maxPos = ch - area.h;
		int32_t pos = itemStart * (int32_t)itemSize + pixelOffset;
		if(travel > 0 && maxPos > 0)
			th.y += travel * pos / maxPos;
		return th;
	}

	void sbJumpTo(int32_t y) {
		grect_t t = sbTrack();
		grect_t th = sbThumb();
		int32_t travel = t.h - th.h;
		int32_t maxPos = contentH() - area.h;
		if(travel <= 0 || maxPos <= 0)
			return;
		int32_t target = (y - t.y) * maxPos / travel;
		if(target < 0) target = 0;
		if(target > maxPos) target = maxPos;
		int32_t pos = itemStart * (int32_t)itemSize + pixelOffset;
		if(onScrollPixels(0, target - pos))
			update();
	}

	int32_t itemAt(int32_t screenY) {
		if(itemSize == 0)
			return -1;
		int32_t y = screenY - getScreenPos().y;
		int32_t sel = (y + pixelOffset) / (int32_t)itemSize + itemStart;
		if(sel < 0 || sel >= (int32_t)itemNum)
			return -1;
		return sel;
	}
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(8), comboPaper(theme));
		graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(8), 1, comboHair(theme));
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index < 0 || index >= (int32_t)box->items.size())
			return;
		/* leave the right strip for the scrollbar */
		int32_t hlW = r.w - X::hidpiSize(8);
		bool highlight = (index == itemSelected);
		if(highlight)
			graph_fill_round(g, r.x, r.y+1, hlW, r.h-2,
					X::hidpiSize(5), theme->basic.selectBGColor);
		uint32_t fg = highlight ? theme->basic.selectColor : theme->basic.docFGColor;

		int32_t tx = r.x + X::hidpiSize(8);
		int32_t tw = hlW - X::hidpiSize(16) - X::hidpiSize(14);
		graph_draw_text_font_align(g, tx, r.y, tw, r.h,
				box->items[index].c_str(), theme->getFont(),
				theme->basic.fontSize, fg, FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);

		int32_t cx = r.x + hlW - X::hidpiSize(10);
		int32_t cy = r.y + r.h/2;
		if(index == box->selected)
			comboCheck(g, cx, cy, X::hidpiSize(11), fg);
		else if(index == box->defaultIndex) {
			/* hollow dot marks the default option while another value is current */
			uint32_t dim = mixc(theme->basic.docFGColor, comboPaper(theme), 45);
			graph_circle(g, cx, cy, X::hidpiSize(3), 1, dim);
		}
	}

	void onEnter(int sel) {
		box->commit(sel);
	}

	bool onIM(xevent_t* ev) {
		if(ev->state == XIM_STATE_PRESS && ev->value.im.value == KEY_ESC) {
			box->close();
			return true;
		}
		return List::onIM(ev);
	}

	bool onMouse(xevent_t* ev) {
		gpos_t ip = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
		bool inSb = scrollable() && ip.x >= area.w - X::hidpiSize(14) &&
				ip.x < area.w && ip.y >= 0 && ip.y < area.h;
		if(ev->state == MOUSE_STATE_DOWN && inSb) {
			grect_t th = sbThumb();
			if(ip.y >= th.y && ip.y < th.y + th.h)
				sbGrabOff = ip.y - th.y;
			else {
				sbGrabOff = th.h/2;
				sbJumpTo(ip.y - sbGrabOff);
			}
			sbDragging = true;
			return true;
		}
		if(sbDragging && (ev->state == MOUSE_STATE_DRAG ||
				ev->state == MOUSE_STATE_MOVE)) {
			sbJumpTo(ip.y - sbGrabOff);
			return true;
		}
		if(ev->state == MOUSE_STATE_UP && sbDragging) {
			sbDragging = false;
			return true;
		}
		/* a click on the scrollbar strip must not enter the item under it */
		if(ev->state == MOUSE_STATE_CLICK && inSb)
			return true;
		return List::onMouse(ev);
	}

	bool onTouch(xevent_t* ev) {
		int32_t num = ev->state;
		if(num > X_TOUCH_MAX)
			num = X_TOUCH_MAX;
		for(int32_t i=0; i<num; i++) {
			const touch_evt_t* t = &ev->value.touch.touchs[i];
			if(t->id >= X_TOUCH_MAX)
				continue;
			if(t->state == TOUCH_STATE_RELEASE) {
				if((int32_t)t->id == touchId) {
					touchId = -1;
					if(!touchMoved && itemSelected >= 0) {
						box->commit(itemSelected);
						return true;
					}
				}
				continue;
			}
			if(t->state == TOUCH_STATE_PRESS) {
				touchId = t->id;
				touchMoved = false;
				touchLastY = t->y;
				int32_t sel = itemAt(t->y);
				if(sel >= 0)
					select(sel);
				return true;
			}
			if(t->state == TOUCH_STATE_MOVE && (int32_t)t->id == touchId) {
				int32_t dy = touchLastY - t->y;
				if(dy != 0) {
					if(abs_32(dy) > (uint32_t)X::hidpiSize(3))
						touchMoved = true;
					if(touchMoved && onScrollPixels(0, dy))
						update();
					touchLastY = t->y;
				}
				return true;
			}
		}
		return touchId >= 0;
	}

	bool onEvent(xevent_t* ev) {
		/* the owner pane may have been hidden/scrolled away under us */
		if(!box->isVisible() || !box->isOpened()) {
			box->close();
			return false;
		}
		return Widget::onEvent(ev);
	}

	void onResize() {
		List::onResize();
		/* the workspace changed under an open list (window resize): the
		   clamped geometry is stale, dismiss instead of spilling out.
		   During open() the box is not marked opened yet, so the initial
		   setArea pass lands here harmlessly. */
		if(box->isOpened())
			box->close();
	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		List::onRepaint(g, theme, r);
		if(!scrollable())
			return;
		/* List leaves the clip on the last item; restore the panel rect */
		graph_set_clip(g, r.x, r.y, r.w, r.h);
		grect_t t = sbTrack();
		grect_t th = sbThumb();
		uint32_t track = mixc(theme->basic.docFGColor, comboPaper(theme), 12);
		uint32_t thumb = mixc(theme->basic.docFGColor, comboPaper(theme), 45);
		graph_fill_round(g, r.x + t.x, r.y + t.y, t.w, t.h, t.w/2, track);
		graph_fill_round(g, r.x + th.x, r.y + th.y, th.w, th.h, th.w/2, thumb);
	}
public:
	ComboPopup(ComboBox* b): box(b), sbDragging(false), sbGrabOff(0),
			touchId(-1), touchLastY(0), touchMoved(false) {
		setAlpha(true);
		visible = false;
		setDefaultScrollType(Scrollable::SCROLL_TYPE_V);
	}

	void reset() {
		itemStart = 0;
		pixelOffset = 0;
		sbDragging = false;
		touchId = -1;
		touchMoved = false;
	}
};

/* ---------------- outside-click catcher ----------------
   A transparent overlay over the whole workspace. While the list is open
   it swallows the press-release-click sequence that lands outside, so
   dismissing the list never fires the widget underneath. */

class ComboCatcher: public Widget {
	ComboBox* box;
	bool armed;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) { }

	bool onEvent(xevent_t* ev) {
		if(!visible)
			return false;
		if(ev->type == XEVT_MOUSE) {
			if(ev->state == MOUSE_STATE_DOWN) {
				if(box->isOpened()) {
					armed = true;
					box->close();
					getRoot()->drag(this);
					return true;
				}
				/* stale catcher (list already closed): step aside */
				hide();
				return false;
			}
			if(armed) {
				if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_DRAG)
					return true;
				if(ev->state == MOUSE_STATE_CLICK) {
					armed = false;
					hide();
					return true;
				}
			}
		}
		return false;
	}

	bool onTouch(xevent_t* ev) {
		/* a press the popup didn't take dismisses the list; the gesture
		   itself falls through to whatever lives underneath */
		int32_t num = ev->state;
		if(num > X_TOUCH_MAX)
			num = X_TOUCH_MAX;
		for(int32_t i=0; i<num; i++) {
			if(ev->value.touch.touchs[i].state == TOUCH_STATE_PRESS) {
				box->close();
				return false;
			}
		}
		return false;
	}
public:
	ComboCatcher(ComboBox* b): box(b), armed(false) {
		setAlpha(true);
		visible = false;
	}
	bool isArmed() { return armed; }
};

/* ---------------- closed control ---------------- */

ComboBox::ComboBox(const std::string& placeholder):
		selected(-1), defaultIndex(-1), placeholder(placeholder),
		itemHeight(0), popupWidth(0), maxPopupHeight(0),
		opened(false), pressed(false), popup(NULL), catcher(NULL),
		selectFunc(NULL), selectFuncArg(NULL) {
}

ComboBox::~ComboBox() {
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

void ComboBox::ensureOverlay() {
	if(popup != NULL)
		return;
	Container* root = getRootContainer();
	if(root == NULL)
		return;
	catcher = new ComboCatcher(this);
	popup = new ComboPopup(this);
	/* catcher first, popup second: events go tail-first so the list wins
	   inside its rect, the catcher takes everything else; paint order is
	   add order so the list draws above the (invisible) catcher */
	root->addOverlay(catcher);
	root->addOverlay(popup);
}

void ComboBox::addItem(const std::string& item) {
	items.push_back(item);
	update();
}

void ComboBox::setItems(const std::vector<std::string>& its) {
	close();
	items = its;
	if(selected >= (int32_t)items.size())
		selected = -1;
	if(defaultIndex >= (int32_t)items.size())
		defaultIndex = -1;
	update();
}

void ComboBox::clearItems() {
	close();
	items.clear();
	selected = -1;
	defaultIndex = -1;
	update();
}

const std::string& ComboBox::getItem(int32_t index) {
	static const std::string empty;
	if(index < 0 || index >= (int32_t)items.size())
		return empty;
	return items[index];
}

int32_t ComboBox::findItem(const std::string& value) {
	for(uint32_t i=0; i<items.size(); i++) {
		if(items[i] == value)
			return (int32_t)i;
	}
	return -1;
}

void ComboBox::setSelected(int32_t index, bool notify) {
	if(index < -1 || index >= (int32_t)items.size())
		return;
	selected = index;
	update();
	if(notify && selectFunc != NULL && index >= 0)
		selectFunc(this, index, selectFuncArg);
}

void ComboBox::setSelected(const std::string& value, bool notify) {
	setSelected(findItem(value), notify);
}

std::string ComboBox::getSelectedText() {
	if(selected < 0 || selected >= (int32_t)items.size())
		return "";
	return items[selected];
}

void ComboBox::setDefault(int32_t index) {
	if(index < 0 || index >= (int32_t)items.size())
		return;
	defaultIndex = index;
	if(selected < 0)
		selected = index;
	update();
}

void ComboBox::setDefault(const std::string& value) {
	int32_t idx = findItem(value);
	if(idx >= 0)
		setDefault(idx);
	else {
		/* value not in the list (e.g. a removed pack): still show it */
		placeholder = value;
		update();
	}
}

void ComboBox::setPlaceholder(const std::string& text) {
	placeholder = text;
	update();
}

void ComboBox::setItemHeight(uint32_t h) {
	itemHeight = h;
}

void ComboBox::setPopupWidth(uint32_t w) {
	popupWidth = w;
}

void ComboBox::setMaxPopupHeight(uint32_t h) {
	maxPopupHeight = h;
}

void ComboBox::setSelectFunc(ComboSelectFuncT func, void* arg) {
	selectFunc = func;
	selectFuncArg = arg;
}

void ComboBox::open() {
	if(opened || disabled || items.empty() || area.w <= 0)
		return;
	RootWidget* root = getRoot();
	if(root == NULL)
		return;
	ensureOverlay();
	if(popup == NULL)
		return;

	grect_t wa = root->getRootArea(false);
	grect_t ca = getRootArea(false);
	int32_t gap = X::hidpiSize(2);
	int32_t ih = itemHeight > 0 ? (int32_t)itemHeight : X::hidpiSize(26);
	int32_t pad = X::hidpiSize(4);

	int32_t pw = popupWidth > 0 ? (int32_t)popupWidth : ca.w;
	if(pw > wa.w)
		pw = wa.w;

	int32_t want = (int32_t)items.size()*ih + 2*pad;
	int32_t cap = maxPopupHeight > 0 ? (int32_t)maxPopupHeight : X::hidpiSize(220);
	if(want > cap)
		want = cap;

	/* the list bottom must stay inside the window workspace: shrink to
	   the room below, or flip above when there is more room there */
	int32_t below = wa.y + wa.h - (ca.y + ca.h) - gap;
	int32_t above = ca.y - wa.y - gap;
	int32_t ph, py;
	if(want <= below) {
		ph = want;
		py = ca.y + ca.h + gap;
	}
	else if(above > below) {
		ph = want < above ? want : above;
		py = ca.y - gap - ph;
	}
	else {
		ph = want < below ? want : below;
		py = ca.y + ca.h + gap;
	}
	if(ph < ih + 2*pad) {
		/* barely any room on either side: one row, bottom flush with the
		   workspace edge so it never spills out of the window */
		ph = ih + 2*pad;
		if(ph > wa.h)
			ph = wa.h;
		py = wa.y + wa.h - ph;
	}
	int32_t px = ca.x;
	if(px + pw > wa.x + wa.w)
		px = wa.x + wa.w - pw;
	if(px < wa.x)
		px = wa.x;

	popup->reset();
	popup->setArea(px, py, pw, ph);
	popup->setItemSize(ih);
	popup->setItemMargin(pad);
	popup->setItemNum(items.size());
	popup->select(selected >= 0 ? selected : 0);

	catcher->setArea(wa.x, wa.y, wa.w, wa.h);
	catcher->show();
	popup->show();
	opened = true;
	pressed = false;
	root->focus(popup);
	update();
}

void ComboBox::close() {
	if(!opened)
		return;
	opened = false;
	pressed = false;
	if(popup != NULL)
		popup->hide();
	/* an armed catcher stays up to swallow the rest of the outside click */
	if(catcher != NULL && !catcher->isArmed())
		catcher->hide();
	RootWidget* root = getRoot();
	if(root != NULL && root->getFocused() == popup)
		root->focus(this);
	update();
}

void ComboBox::commit(int32_t index) {
	if(index < 0 || index >= (int32_t)items.size()) {
		close();
		return;
	}
	selected = index;
	close();
	update();
	if(selectFunc != NULL)
		selectFunc(this, index, selectFuncArg);
}

void ComboBox::onMove() {
	/* scrolled or re-laid out while open: the anchor moved, dismiss */
	if(opened)
		close();
}

void ComboBox::onResize() {
	if(opened)
		close();
}

void ComboBox::onUnfocus() {
	if(!opened)
		return;
	RootWidget* root = getRoot();
	/* focus moving to our own popup is the open path, not a dismissal */
	if(root == NULL || root->getFocused() != popup)
		close();
}

bool ComboBox::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_DOWN) {
		pressed = true;
		RootWidget* root = getRoot();
		if(root != NULL)
			root->focus(this);
		update();
		return true;
	}
	if(ev->state == MOUSE_STATE_UP) {
		pressed = false;
		update();
		return true;
	}
	if(ev->state == MOUSE_STATE_CLICK) {
		pressed = false;
		if(opened)
			close();
		else
			open();
		return true;
	}
	return false;
}

bool ComboBox::onIM(xevent_t* ev) {
	if(ev->state == XIM_STATE_PRESS && !opened) {
		if(ev->value.im.value == KEY_ENTER ||
				ev->value.im.value == KEY_SPACE ||
				ev->value.im.value == KEY_DOWN) {
			open();
			return true;
		}
	}
	return false;
}

void ComboBox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	uint32_t paper = comboPaper(theme);
	uint32_t ink = theme->basic.docFGColor;
	uint32_t fill = (pressed || opened) ? mixc(ink, paper, 10) : paper;
	graph_fill_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), fill);
	uint32_t rim = opened ? theme->basic.selectBGColor : comboHair(theme);
	graph_round(g, r.x, r.y, r.w, r.h, X::hidpiSize(6), 1, rim);

	/* caret: chevron down closed, up while the list is open */
	int32_t zone = X::hidpiSize(24);
	int32_t cx = r.x + r.w - zone/2 - X::hidpiSize(2);
	int32_t cy = r.y + r.h/2;
	int32_t cs = X::hidpiSize(4);
	int32_t lw = X::hidpiSize(1);
	if(lw < 1)
		lw = 1;
	uint32_t caretC = disabled ? mixc(ink, paper, 30) : mixc(ink, paper, 65);
	int32_t dy = opened ? -cs/2 : cs/2;
	graph_wline(g, cx-cs, cy-dy, cx, cy+dy, lw, caretC);
	graph_wline(g, cx, cy+dy, cx+cs, cy-dy, lw, caretC);

	std::string text = selected >= 0 ? items[selected] : placeholder;
	uint32_t fg = disabled ? mixc(ink, paper, 35) :
			(selected >= 0 ? ink : mixc(ink, paper, 45));
	font_t* font = theme->getFont();
	if(font == NULL || text.empty())
		return;
	int32_t pad = X::hidpiSize(10);
	int32_t avail = r.w - zone - pad - X::hidpiSize(2);
	if(avail <= 0)
		return;
	uint32_t tw, th;
	font_text_size(text.c_str(), font, theme->basic.fontSize, &tw, &th);
	if((int32_t)tw > avail) {
		/* head ellipsis: keep the start of the name, drop the tail */
		std::string fit = text;
		while(!fit.empty()) {
			std::string cand = fit + "..";
			font_text_size(cand.c_str(), font, theme->basic.fontSize, &tw, &th);
			if((int32_t)tw <= avail) {
				fit = cand;
				break;
			}
			fit.erase(fit.size()-1);
		}
		text = fit;
	}
	graph_draw_text_font_align(g, r.x + pad, r.y, avail, r.h,
			text.c_str(), font, theme->basic.fontSize, fg,
			FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
}

}