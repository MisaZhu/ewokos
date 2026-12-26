#include <Widget/LabelButton.h>

namespace Ewok {

void LabelButton::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Button::onRepaint(g, theme, r);
	if(hasStyle())
		paintCaption(g, theme, r, label.c_str());
}

void LabelButton::paintDown(graph_t* g, XTheme* theme, const grect_t& r) {
	Button::paintDown(g, theme, r);

	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, theme->basic.fgColor, FONT_ALIGN_CENTER);
}

void LabelButton::paintUp(graph_t* g, XTheme* theme, const grect_t& r) {
	Button::paintUp(g, theme, r);
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, theme->basic.fgColor, FONT_ALIGN_CENTER);
}

void LabelButton::paintDisabled(graph_t* g, XTheme* theme, const grect_t& r) {
	Button::paintDisabled(g, theme, r);
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	graph_draw_text_font_align(g, r.x, r.y, r.w, r.h,
			label.c_str(), font, theme->basic.fontSize, theme->basic.fgDisableColor, FONT_ALIGN_CENTER);
}

void LabelButton::setLabel(const string& label) {
	this->label = label;
	update();
}

void LabelButton::setAttr(const string& attr, json_var_t*value) {
	Widget::setAttr(attr, value);
	if(attr == "label") {
		setLabel(json_var_get_str(value));
	}
}

}