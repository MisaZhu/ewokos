#include <Widget/OtpInput.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
using namespace Ewok;

OtpInput::OtpInput(int n, const string& v) : count(n > 0 ? n : 1), value(v) {
	alpha = true;
	if((int)value.size() > count)
		value = value.substr(0, count);
}

void OtpInput::setCount(int v) {
	if(v < 1) v = 1;
	count = v;
	if((int)value.size() > count)
		value = value.substr(0, count);
	update();
}

void OtpInput::setValue(const string& v) {
	string out;
	for(size_t i = 0; i < v.size() && (int)out.size() < count; i++)
		if(v[i] >= '0' && v[i] <= '9')
			out += v[i];
	if(value == out)
		return;
	value = out;
	update();
}

bool OtpInput::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		update();
		return true;
	}
	return Widget::onMouse(ev);
}

bool OtpInput::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	bool changed = false;
	if(v == KEY_BACKSPACE || v == CONSOLE_LEFT) {
		if(!value.empty()) {
			value.erase(value.size() - 1);
			changed = true;
		}
	}
	else if(v >= '0' && v <= '9') {
		if((int)value.size() < count) {
			value += (char)v;
			changed = true;
		}
	}
	if(changed) {
		if(onChange)
			onChange(value);
		update();
	}
	return changed;
}

void OtpInput::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	int left = ControlUtil::insetLeft(s);
	int right = ControlUtil::insetRight(s);
	int top = ControlUtil::insetTop(s);
	int bottom = ControlUtil::insetBottom(s);
	int w = r.w - left - right;
	int h = r.h - top - bottom;
	if(w <= 0 || h <= 0 || count <= 0)
		return;
	int gap = (s != NULL && s->gap > 0) ? s->gap : 8;
	int bw = (w - gap * (count - 1)) / count;
	if(bw > 48) bw = 48;
	if(bw < 8) bw = 8;
	int total = bw * count + gap * (count - 1);
	int x0 = r.x + left + (w - total) / 2;
	int boxH = h > 56 ? 56 : h;
	int y = r.y + top + (h - boxH) / 2;
	RootWidget* root = getRoot();
	uint32_t accent = root != NULL ? root->styleTheme()->accent : 0xff0a84ff;
	uint32_t edge = (s != NULL && s->hasBorderColor) ? s->borderColor :
		(theme != NULL ? theme->basic.fgColor : 0xff888888);
	uint32_t ink = ControlUtil::textColor(s, theme, disabled);
	uint32_t fill = theme != NULL ? theme->basic.bgColor : 0xffffffff;
	int radius = (s != NULL && s->radius > 0) ? s->radius : 6;
	if(radius > bw / 2) radius = bw / 2;
	int active = focused() ? (int)value.size() : -1;
	Style tmp{}; if(s != NULL) tmp = *s;
	tmp.hasColor = true;
	tmp.color = ink;
	tmp.opacity = 100;
	for(int i = 0; i < count; i++) {
		int x = x0 + i * (bw + gap);
		ControlUtil::fillRound(g, x, y, bw, boxH, radius, fill);
		ControlUtil::contourRound(g, x, y, bw, boxH, radius, i == active ? 2 : 1,
				i == active ? accent : edge);
		if(i < (int)value.size()) {
			char ch[2] = {value[i], 0};
			grect_t tr = {x, y, bw, boxH};
			ControlUtil::drawText(g, theme, tr, ch, &tmp, FONT_ALIGN_CENTER, disabled);
		}
	}
}
