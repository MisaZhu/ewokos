#include <Widget/ListBase.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/keydef.h>

namespace Ewok {

ListBase::ListBase() {
	itemNum = 0;
	itemStart = 0;
	itemMargin = 2;
	itemSelected = 0;
	pixelOffset = 0;
	wheelStep = 0;
}

ListBase::~ListBase(void) {
}

void ListBase::drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
	if(!isAlpha())
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
}

void ListBase::onSelect(int sel) {
}

void ListBase::onUnselect(int sel) {
}

void ListBase::onEnter(int sel) {
}


void ListBase::selectByMouse(xevent_t* ev) {
}

void ListBase::enterByMouse(xevent_t* ev) {
}

bool ListBase::onMouse(xevent_t* ev) {
	bool ret = Scrollable::onMouse(ev);

	if(ev->state == MOUSE_STATE_DOWN) {
		selectByMouse(ev);
		ret = true;
	}
	else if(ev->state == MOUSE_STATE_MOVE) {
		if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ||
				ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN) {
			/* one wheel notch = a fixed pixel step (a fraction of an item) so
			 * scrolling is smooth rather than jumping whole entries */
			int32_t step = wheelStep;
			if(step <= 0) {
				step = getScrollUnit() / 3;
				if(step < 8)
					step = 8;
			}
			bool up = (ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP);
			/*pixel pos grows towards the list end (same convention as the
			  drag path: pointer up = content down), so wheel down adds*/
			if(up)
				step = -step;
			if(defaultScrollType == SCROLL_TYPE_H)
				onScrollPixels(step, 0);
			else
				onScrollPixels(0, step);
			ret = true;
		}
	}
	else if(ev->state == MOUSE_STATE_CLICK) {
		enterByMouse(ev);
		ret = true;
	}

	if(ret)
		update();
	return ret;
}

int32_t ListBase::getScrollUnit() {
	return 0;
}

void ListBase::setWheelStep(int32_t step) {
	wheelStep = step;
}

void ListBase::select(int sel) {
	if(sel < 0 || sel >= itemNum) {
		onUnselect(sel);
		itemSelected = -1;
	}
	else {
		itemSelected = sel;
		onSelect(sel);
	}
	update();
}

void ListBase::enter(int sel) {
	if(sel < 0 || sel >= itemNum)
		return;
	onEnter(sel);
}

void ListBase::setItemNum(uint32_t num) {
	itemNum = num;
	onResize();
}

void ListBase::setItemMargin(uint32_t margin) {
	itemMargin = margin;
	onResize();
}

}