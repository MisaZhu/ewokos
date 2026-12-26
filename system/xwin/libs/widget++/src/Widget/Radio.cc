#include <Widget/Radio.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
#include <string.h>
using namespace Ewok;

Radio::Radio(const string& text) : label(text), checked(false), group(NULL) {
	alpha = true;
}

void Radio::setChecked(bool value) {
	if(checked == value)
		return;
	checked = value;
	update();
}

void Radio::setLabel(const string& text) {
	label = text;
	update();
}

void Radio::requestSelect() {
	if(disabled)
		return;
	if(group != NULL) {
		group->notifyChanged(this);
		return;
	}
	if(onChange)
		onChange(true);
	else
		setChecked(true);
}

bool Radio::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		requestSelect();
		return true;
	}
	return Widget::onMouse(ev);
}

bool Radio::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_SPACE || v == KEY_ENTER) {
		requestSelect();
		return true;
	}
	if(group != NULL) {
		bool move = group->isHorizontal() ?
			(v == KEY_LEFT || v == KEY_RIGHT) : (v == KEY_UP || v == KEY_DOWN);
		if(move) {
			uint32_t n = group->size();
			for(uint32_t i = 0; i < n; i++) {
				if(group->getRadio(i) == this) {
					int next = (int)i + ((v == KEY_RIGHT || v == KEY_DOWN) ? 1 : -1);
					if(next < 0) next = (int)n - 1;
					if(next >= (int)n) next = 0;
					Radio* r = group->getRadio(next);
					if(r != NULL && !r->disabled) {
						if(RootWidget* root = getRoot())
							root->focus(r);
						group->notifyChanged(r);
					}
					return true;
				}
			}
		}
	}
	return false;
}

void Radio::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	int availH = r.h - ControlUtil::insetTop(s) - ControlUtil::insetBottom(s);
	int dia = availH - 4;
	if(dia > 20) dia = 20;
	if(dia < 8) dia = 8;
	int x = r.x + ControlUtil::insetLeft(s);
	int y = r.y + (r.h - dia) / 2;
	int radius = dia / 2;
	RootWidget* root = getRoot();
	uint32_t accent = root != NULL ? root->styleTheme()->accent : 0xff0a84ff;
	uint32_t ring = checked ? accent : ((s != NULL && s->hasBorderColor) ? s->borderColor :
			(theme != NULL ? theme->basic.fgColor : 0xff000000));
	uint32_t fill = theme != NULL ? theme->basic.bgColor : 0xffffffff;
	graph_fill_circle(g, x + radius, y + radius, radius, fill);
	graph_circle(g, x + radius, y + radius, radius, 1, ring);
	if(checked) {
		int dot = radius / 2;
		if(dot < 2) dot = 2;
		graph_fill_circle(g, x + radius, y + radius, dot, accent);
	}
	if(!label.empty()) {
		int tx = x + dia + 8;
		grect_t tr = {tx, r.y + ControlUtil::insetTop(s), r.x + r.w - ControlUtil::insetRight(s) - tx,
			r.h - ControlUtil::insetTop(s) - ControlUtil::insetBottom(s)};
		ControlUtil::drawText(g, theme, tr, label.c_str(), s,
				FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER, disabled);
	}
}

RadioGroup::RadioGroup() : horizontal(false) {
	setType(Container::VERTICAL);
}

void RadioGroup::add(Widget* child) {
	Container::add(child);
	if(child != NULL && strcmp(child->styleType(), "Radio") == 0) {
		Radio* r = static_cast<Radio*>(child);
		r->group = this;
		radios.push_back(r);
	}
}

void RadioGroup::setAxis(bool horiz) {
	if(horizontal == horiz)
		return;
	horizontal = horiz;
	setType(horiz ? Container::HORIZONTAL : Container::VERTICAL);
	update();
}

Radio* RadioGroup::getRadio(int index) {
	if(index < 0 || index >= (int)radios.size())
		return NULL;
	return radios[index];
}

int RadioGroup::getSelected() {
	for(uint32_t i = 0; i < radios.size(); i++)
		if(radios[i]->isChecked())
			return (int)i;
	return -1;
}

void RadioGroup::setSelected(int index) {
	for(uint32_t i = 0; i < radios.size(); i++)
		radios[i]->setChecked((int)i == index);
}

void RadioGroup::notifyChanged(Radio* radio) {
	for(uint32_t i = 0; i < radios.size(); i++) {
		if(radios[i] == radio) {
			if(onChange) {
				onChange((int)i);
			}
			else {
				setSelected((int)i);
				if(radio->onChange)
					radio->onChange(true);
			}
			return;
		}
	}
}

bool RadioGroup::onIM(xevent_t* ev) {
	return Container::onIM(ev);
}
