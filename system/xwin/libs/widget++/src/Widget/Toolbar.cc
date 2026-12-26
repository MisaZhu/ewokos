#include <Widget/Toolbar.h>
#include <Widget/ControlUtil.h>
using namespace Ewok;

Toolbar::Toolbar() {
	setType(Container::HORIZONTAL);
	alpha = true;
}

ToolbarGroup::ToolbarGroup() {
	setType(Container::HORIZONTAL);
	alpha = true;
}

ToolbarSeparator::ToolbarSeparator(bool horiz) : horizontal(horiz) {
	alpha = true;
}

void ToolbarSeparator::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle()) {
		paintStyle(g, theme, r, false);
		return;
	}
	if(theme == NULL)
		return;
	uint32_t c = theme->basic.fgDisableColor;
	if(horizontal) {
		int y = r.y + r.h / 2;
		graph_fill_rect(g, r.x + 4, y, r.w - 8, 1, c);
	}
	else {
		int x = r.x + r.w / 2;
		graph_fill_rect(g, x, r.y + 4, 1, r.h - 8, c);
	}
}
