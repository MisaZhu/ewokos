#include <Widget/Link.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
using namespace Ewok;

Link::Link(const string& t, const string& h) : text(t), href(h), underline(true), current(false) {
	alpha = true;
}

void Link::setText(const string& value) {
	text = value;
	update();
}

void Link::setHref(const string& value) {
	href = value;
	update();
}

void Link::open() {
	if(disabled)
		return;
	if(onOpen)
		onOpen(href);
	if(onPress)
		onPress();
}

bool Link::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		open();
		return true;
	}
	return Widget::onMouse(ev);
}

bool Link::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_SPACE || v == KEY_ENTER) {
		open();
		return true;
	}
	return false;
}

void Link::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	int padL = (s != NULL ? ControlUtil::positive(s->paddingLeft) : 0) +
		(s != NULL && s->borderWidth > 0 ? s->borderWidth : 0);
	uint32_t ink = ControlUtil::textColor(s, theme, disabled);
	if(s == NULL || !s->hasColor) {
		RootWidget* root = getRoot();
		ink = root != NULL ? root->styleTheme()->accent : 0xff2563eb;
	}
	if(theme != NULL && theme->getFont() != NULL && !text.empty()) {
		int size = ControlUtil::fontSize(s, theme);
		grect_t tr = {r.x + padL, r.y, r.w - 2 * padL, r.h};
		graph_draw_text_font_align(g, tr.x, tr.y, tr.w, tr.h, text.c_str(), theme->getFont(),
				size, ink, FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
		if(underline || current) {
			int tw = 0, th = 0;
			font_text_size(text.c_str(), theme->getFont(), size, (uint32_t*)&tw, (uint32_t*)&th);
			int lineY = r.y + (r.h + size) / 2 - 1;
			graph_fill_rect(g, tr.x, lineY, tw, 1, ink);
		}
	}
}
