#include <Widget/Tabs.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
#include <string.h>
using namespace Ewok;

Tab::Tab(const string& text) : label(text), selectedFlag(false), tabs(NULL) {
	alpha = true;
}

void Tab::setSelected(bool value) {
	if(selectedFlag == value)
		return;
	selectedFlag = value;
	update();
}

void Tab::setLabel(const string& text) {
	label = text;
	update();
}

void Tab::requestPress() {
	if(disabled)
		return;
	if(onPress)
		onPress();
	if(tabs != NULL)
		tabs->notifyTab(this);
	else if(!onPress)
		setSelected(!selectedFlag);
}

bool Tab::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		requestPress();
		return true;
	}
	return Widget::onMouse(ev);
}

bool Tab::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_SPACE || v == KEY_ENTER) {
		requestPress();
		return true;
	}
	if(tabs != NULL) {
		if(v == KEY_LEFT || v == KEY_UP) {
			tabs->moveFocus(this, -1);
			return true;
		}
		if(v == KEY_RIGHT || v == KEY_DOWN || v == KEY_TAB) {
			tabs->moveFocus(this, 1);
			return true;
		}
		if(v == KEY_HOME) {
			Tab* first = tabs->getTab(0);
			if(first != NULL) {
				if(RootWidget* root = getRoot())
					root->focus(first);
				tabs->notifyTab(first);
			}
			return true;
		}
		if(v == KEY_END) {
			int last = (int)tabs->size() - 1;
			Tab* t = tabs->getTab(last);
			if(t != NULL) {
				if(RootWidget* root = getRoot())
					root->focus(t);
				tabs->notifyTab(t);
			}
			return true;
		}
	}
	return false;
}

void Tab::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, true);
		paintCaption(g, theme, r, label.c_str());
		return;
	}
	graph_fill_rect(g, r.x, r.y, r.w, r.h, selectedFlag ? theme->basic.selectBGColor : theme->basic.bgColor);
	font_t* font = theme->getFont();
	if(font != NULL)
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h, label.c_str(), font,
				theme->basic.fontSize, selectedFlag ? theme->basic.selectColor : theme->basic.fgColor,
				FONT_ALIGN_CENTER);
}

Tabs::Tabs() : selectedIndex(-1) {
	setType(Container::HORIZONTAL);
	alpha = true;
}

void Tabs::add(Widget* child) {
	Container::add(child);
	if(child != NULL && strcmp(child->styleType(), "Tab") == 0) {
		Tab* t = static_cast<Tab*>(child);
		t->tabs = this;
		items.push_back(t);
		int index = (int)items.size() - 1;
		if(t->isSelected())
			selectedIndex = index;
		else if(selectedIndex == index)
			t->setSelected(true);
	}
}

Tab* Tabs::getTab(int index) {
	if(index < 0 || index >= (int)items.size())
		return NULL;
	return items[index];
}

void Tabs::setSelected(int index) {
	selectedIndex = index;
	for(uint32_t i = 0; i < items.size(); i++)
		items[i]->setSelected((int)i == index);
}

void Tabs::notifyTab(Tab* tab) {
	int index = -1;
	for(uint32_t i = 0; i < items.size(); i++)
		if(items[i] == tab) { index = (int)i; break; }
	if(index < 0)
		return;
	if(onChange) {
		onChange(index);
		return;
	}
	setSelected(index);
}

void Tabs::moveFocus(Tab* from, int direction) {
	int n = (int)items.size();
	if(n == 0)
		return;
	int index = -1;
	for(int i = 0; i < n; i++)
		if(items[i] == from) { index = i; break; }
	if(index < 0)
		return;
	for(int step = 0; step < n; step++) {
		index = (index + direction + n) % n;
		if(!items[index]->disabled) {
			if(RootWidget* root = getRoot())
				root->focus(items[index]);
			notifyTab(items[index]);
			return;
		}
	}
}
