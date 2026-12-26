#include <Widget/Toggle.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
#include <string.h>
using namespace Ewok;

Toggle::Toggle(const string& text) : label(text), pressed(false), group(NULL) {
	alpha = true;
}

void Toggle::setPressed(bool value) {
	if(pressed == value)
		return;
	pressed = value;
	update();
}

void Toggle::setLabel(const string& text) {
	label = text;
	update();
}

void Toggle::requestChange() {
	if(disabled)
		return;
	bool next = !pressed;
	if(group != NULL && next && group->isExclusive())
		group->clearOthers(this);
	if(onChange)
		onChange(next);
	else
		setPressed(next);
	if(group != NULL)
		group->notifyChanged(this, next);
}

bool Toggle::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		requestChange();
		return true;
	}
	return Widget::onMouse(ev);
}

bool Toggle::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_SPACE || v == KEY_ENTER) {
		requestChange();
		return true;
	}
	return false;
}

void Toggle::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, true);
		paintCaption(g, theme, r, label.c_str());
		return;
	}
	uint32_t bg = pressed ? theme->basic.selectBGColor : theme->basic.bgColor;
	graph_fill_rect(g, r.x, r.y, r.w, r.h, bg);
	font_t* font = theme->getFont();
	if(font != NULL && !label.empty())
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h, label.c_str(), font,
				theme->basic.fontSize, pressed ? theme->basic.selectColor : theme->basic.fgColor,
				FONT_ALIGN_CENTER);
}

ToggleGroup::ToggleGroup() : exclusive(false) {
	setType(Container::HORIZONTAL);
}

void ToggleGroup::add(Widget* child) {
	Container::add(child);
	if(child != NULL && strcmp(child->styleType(), "Toggle") == 0) {
		Toggle* t = static_cast<Toggle*>(child);
		t->group = this;
		items.push_back(t);
	}
}

Toggle* ToggleGroup::getItem(int index) {
	if(index < 0 || index >= (int)items.size())
		return NULL;
	return items[index];
}

void ToggleGroup::clearOthers(Toggle* except) {
	for(uint32_t i = 0; i < items.size(); i++)
		if(items[i] != except)
			items[i]->setPressed(false);
}

void ToggleGroup::notifyChanged(Toggle* item, bool next) {
	if(onChange)
		onChange(item, next);
}
