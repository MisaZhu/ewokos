#include <Widget/Checkbox.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <ewoksys/keydef.h>
using namespace Ewok;

Checkbox::Checkbox(const string& text) : label(text), checked(false), indeterminate(false), invalid(false) {
	alpha = true;
}

void Checkbox::setChecked(bool value) {
	if(checked == value)
		return;
	checked = value;
	if(value)
		indeterminate = false;
	update();
}

void Checkbox::setIndeterminate(bool value) {
	if(indeterminate == value)
		return;
	indeterminate = value;
	update();
}

void Checkbox::setLabel(const string& text) {
	label = text;
	update();
}

void Checkbox::requestChange() {
	if(disabled)
		return;
	bool next = indeterminate ? true : !checked;
	if(onChange) {
		onChange(next);
		return;
	}
	indeterminate = false;
	checked = next;
	update();
}

bool Checkbox::onMouse(xevent_t* ev) {
	if(ev->state == MOUSE_STATE_CLICK) {
		if(RootWidget* root = getRoot())
			root->focus(this);
		requestChange();
		return true;
	}
	return Widget::onMouse(ev);
}

bool Checkbox::onIM(xevent_t* ev) {
	if(ev->state != XIM_STATE_PRESS)
		return false;
	uint32_t v = ev->value.im.value;
	if(v == KEY_SPACE || v == KEY_ENTER) {
		requestChange();
		return true;
	}
	return false;
}

void Checkbox::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	int availH = r.h - ControlUtil::insetTop(s) - ControlUtil::insetBottom(s);
	int box = availH - 4;
	if(box > 20) box = 20;
	if(box < 8) box = 8;
	int x = r.x + ControlUtil::insetLeft(s);
	int y = r.y + (r.h - box) / 2;
	RootWidget* root = getRoot();
	uint32_t accent = root != NULL ? root->styleTheme()->accent : 0xff0a84ff;
	uint32_t onAccent = root != NULL ? root->styleTheme()->onAccent : 0xffffffff;
	int radius = (s != NULL && s->radius > 0) ? s->radius : 4;
	if(radius > box / 2) radius = box / 2;
	bool active = checked || indeterminate;
	uint32_t fill = active ? accent : (theme != NULL ? theme->basic.bgColor : 0xffffffff);
	uint32_t edge = active ? accent : ((s != NULL && s->hasBorderColor) ? s->borderColor :
			(theme != NULL ? theme->basic.fgColor : 0xff000000));
	ControlUtil::fillRound(g, x, y, box, box, radius, fill);
	ControlUtil::contourRound(g, x, y, box, box, radius, 1, edge);
	grect_t mark = {x + 2, y + 2, box - 4, box - 4};
	if(indeterminate)
		ControlUtil::minusMark(g, mark, onAccent);
	else if(checked)
		ControlUtil::checkMark(g, mark, onAccent);

	if(!label.empty()) {
		int tx = x + box + 8;
		grect_t tr = {tx, r.y + ControlUtil::insetTop(s), r.x + r.w - ControlUtil::insetRight(s) - tx,
			r.h - ControlUtil::insetTop(s) - ControlUtil::insetBottom(s)};
		ControlUtil::drawText(g, theme, tr, label.c_str(), s,
				FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER, disabled);
	}
}
