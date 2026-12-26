#ifndef WIDGET_SCROLLVIEW_HH
#define WIDGET_SCROLLVIEW_HH

#include <Widget/Container.h>

namespace Ewok {

/* Scrollable viewport with clipped content, wheel/drag scrolling and a
 * draggable scrollbar. Set the content widget with setContent() and its
 * total height with setContentHeight() (e.g. when accordions expand). */
class ScrollView: public Container {
	static const int32_t SCROLLBAR_SPACE = 14;
	static const int32_t SCROLLBAR_INSET = 4;
	Widget* content;
	int32_t contentHeight;
	int32_t scrollY;
	int32_t scrollStep;
	bool laying;
	bool barDrag;
	bool contentDrag;
	int32_t barGrab;
	int32_t dragStartY;
	int32_t dragStartScroll;

	int32_t maxScroll() const {
		return contentHeight > area.h ? contentHeight - area.h : 0;
	}
	int32_t trackH() const { return area.h - SCROLLBAR_INSET * 2; }
	int32_t thumbH() const {
		int32_t th = trackH();
		if(contentHeight <= 0 || th <= 0)
			return 0;
		th = (int32_t)((int64_t)th * area.h / contentHeight);
		if(th < 32)
			th = 32;
		if(th > trackH())
			th = trackH();
		return th;
	}
	int32_t thumbY() const {
		int32_t maxS = maxScroll();
		if(maxS <= 0)
			return SCROLLBAR_INSET;
		int32_t span = trackH() - thumbH();
		if(span < 0)
			span = 0;
		return SCROLLBAR_INSET + (int32_t)((int64_t)span * scrollY / maxS);
	}
	void applyScroll() {
		RootWidget* root = getRoot();
		if(root != NULL)
			root->markFull();
		else
			update();
	}
	void barMove(int32_t localY) {
		int32_t maxS = maxScroll();
		int32_t span = trackH() - thumbH();
		if(span <= 0 || maxS <= 0)
			return;
		int32_t ty = localY - SCROLLBAR_INSET - barGrab;
		if(ty < 0)
			ty = 0;
		if(ty > span)
			ty = span;
		scrollTo((int32_t)((int64_t)ty * maxS / span));
	}
public:
	ScrollView(): content(NULL), contentHeight(0), scrollY(0), scrollStep(56),
			laying(false), barDrag(false), contentDrag(false), barGrab(0),
			dragStartY(0), dragStartScroll(0) {
		setType(Container::FIXED);
		setClipChildren(true);
	}

	void clearContent() {
		Container::clear();
		content = NULL;
		scrollY = 0;
		contentHeight = 0;
		barDrag = false;
		contentDrag = false;
	}

	void setContent(Widget* w) {
		content = w;
		if(w != NULL)
			Container::add(w);
		layout();
	}

	void setContentHeight(int32_t h) {
		if(h < 0)
			h = 0;
		contentHeight = h;
		if(scrollY > maxScroll())
			scrollY = maxScroll();
		layout();
		applyScroll();
	}

	void scrollTo(int32_t y) {
		int32_t maxS = maxScroll();
		if(y < 0)
			y = 0;
		if(y > maxS)
			y = maxS;
		if(y == scrollY)
			return;
		scrollY = y;
		if(content != NULL && !laying) {
			laying = true;
			content->moveTo(0, -scrollY);
			laying = false;
		}
		applyScroll();
	}

	void scrollBy(int32_t dy) { scrollTo(scrollY + dy); }

protected:
	void onLayout() override {
		if(content == NULL || laying || area.w <= 0 || area.h <= 0)
			return;
		if(scrollY > maxScroll())
			scrollY = maxScroll();
		if(scrollY < 0)
			scrollY = 0;
		int32_t cw = area.w - SCROLLBAR_SPACE;
		if(cw < 0)
			cw = 0;
		laying = true;
		content->setArea(0, -scrollY, cw, contentHeight);
		laying = false;
	}

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
		if(hasStyle())
			paintStyle(g, theme, r, false);
		if(maxScroll() <= 0 || area.h <= 0)
			return;
		int32_t barW = 6;
		int32_t bx = r.x + r.w - barW - SCROLLBAR_INSET;
		int32_t th = trackH();
		int32_t hh = thumbH();
		if(th <= 0 || hh <= 0)
			return;
		graph_fill_round(g, bx, r.y + SCROLLBAR_INSET, barW, th, barW / 2, 0xffe2e8f0);
		graph_fill_round(g, bx, r.y + thumbY(), barW, hh, barW / 2, 0xff94a3b8);
	}

	bool onEvent(xevent_t* ev) override {
		if(ev->type == XEVT_MOUSE) {
			gpos_t lp = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
			bool inside = (lp.x >= 0 && lp.x < area.w && lp.y >= 0 && lp.y < area.h);
			if(inside) {
				int32_t button = ev->value.mouse.button;
				if(ev->state == MOUSE_STATE_MOVE &&
						(button == MOUSE_BUTTON_SCROLL_UP || button == MOUSE_BUTTON_SCROLL_DOWN)) {
					scrollBy(button == MOUSE_BUTTON_SCROLL_UP ? -scrollStep : scrollStep);
					return true;
				}
				if(barDrag) {
					if(ev->state == MOUSE_STATE_DRAG) {
						barMove(lp.y);
						return true;
					}
					if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK) {
						barDrag = false;
						return true;
					}
				}
				if(contentDrag) {
					if(ev->state == MOUSE_STATE_DRAG) {
						scrollTo(dragStartScroll - (lp.y - dragStartY));
						return true;
					}
					if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK) {
						contentDrag = false;
						applyScroll();
						return true;
					}
				}
				if(ev->state == MOUSE_STATE_DOWN && maxScroll() > 0 &&
						lp.x >= area.w - SCROLLBAR_SPACE) {
					int32_t py = thumbY();
					int32_t hh = thumbH();
					barDrag = true;
					if(lp.y >= py && lp.y < py + hh)
						barGrab = lp.y - py;
					else {
						barGrab = hh / 2;
						barMove(lp.y);
					}
					return true;
				}
			}
			bool ret = Container::onEvent(ev);
			if(inside && ev->state == MOUSE_STATE_DOWN && !ret && maxScroll() > 0) {
				contentDrag = true;
				dragStartY = lp.y;
				dragStartScroll = scrollY;
			}
			return ret;
		}
		return Container::onEvent(ev);
	}
};

}

#endif
