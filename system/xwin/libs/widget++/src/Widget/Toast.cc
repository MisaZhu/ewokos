#include <Widget/Toast.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
using namespace Ewok;

Toast::Toast(const string& text, int life) : message(text), lifeMs(life), elapsedMs(0) {
	alpha = true;
}

void Toast::setMessage(const string& text) {
	message = text;
	update();
}

void Toast::dismiss() {
	hide();
	if(onDismiss)
		onDismiss(this);
}

bool Toast::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		dismiss();
		return true;
	}
	return Widget::onMouse(ev);
}

void Toast::onTimer(uint32_t timerFPS, uint32_t timerSteps) {
	if(!visible || lifeMs <= 0 || timerFPS == 0)
		return;
	elapsedMs += (int)(1000 / timerFPS);
	if(elapsedMs >= lifeMs)
		dismiss();
}

void Toast::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, true);
		paintCaption(g, theme, r, message.c_str());
		return;
	}
	uint32_t bg = theme != NULL ? theme->basic.selectBGColor : 0xff303030;
	uint32_t fg = theme != NULL ? theme->basic.selectColor : 0xffffffff;
	ControlUtil::fillRound(g, r.x, r.y, r.w, r.h, 6, bg);
	Style tmp{};
	tmp.hasColor = true;
	tmp.color = fg;
	tmp.opacity = 100;
	ControlUtil::drawText(g, theme, r, message.c_str(), &tmp, FONT_ALIGN_CENTER, disabled);
}

ToastStack::ToastStack(int maxToasts) : limit(maxToasts > 0 ? maxToasts : 1) {
	setType(Container::VERTICAL);
	alpha = true;
}

Toast* ToastStack::push(const string& message, int lifeMs) {
	int visible = 0;
	Toast* oldest = NULL;
	for(Widget* w = children; w != NULL; w = w->getNext()) {
		if(w->isVisible() && w->styleType() != NULL && string(w->styleType()) == "Toast") {
			visible++;
			if(oldest == NULL)
				oldest = static_cast<Toast*>(w);
		}
	}
	while(visible >= limit && oldest != NULL) {
		oldest->hide();
		visible--;
		oldest = NULL;
		for(Widget* w = children; w != NULL; w = w->getNext()) {
			if(w->isVisible() && w->styleType() != NULL && string(w->styleType()) == "Toast") {
				oldest = static_cast<Toast*>(w);
				break;
			}
		}
	}
	Toast* toast = new Toast(message, lifeMs);
	toast->setOnDismiss([this](Toast* t) {
		layout();
		update();
		if(onDismiss)
			onDismiss(t);
	});
	Container::add(toast);
	layout();
	update();
	return toast;
}
