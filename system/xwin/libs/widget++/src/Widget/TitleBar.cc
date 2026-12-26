#include <Widget/TitleBar.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
using namespace Ewok;

TitleBar::TitleBar(const string& t, const string& sub) : title(t), subtitle(sub) {
	setType(Container::HORIZONTAL);
	alpha = true;
}

void TitleBar::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else if(theme != NULL) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
		graph_fill_rect(g, r.x, r.y + r.h - 1, r.w, 1, theme->basic.fgDisableColor);
	}
	const Style* s = computedStyle();
	int left = ControlUtil::insetLeft(s);
	int right = ControlUtil::insetRight(s);
	int x = r.x + left;
	grect_t tr = {x, r.y + ControlUtil::insetTop(s), r.w - left - right,
		r.h - ControlUtil::insetTop(s) - ControlUtil::insetBottom(s)};
	if(!title.empty())
		ControlUtil::drawText(g, theme, tr, title.c_str(), s,
				FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER, disabled);
	if(!subtitle.empty()) {
		int size = ControlUtil::fontSize(s, theme);
		int subSize = size > 4 ? size - 2 : size;
		int titleW = 0;
		if(theme != NULL && theme->getFont() != NULL)
			font_text_size(title.c_str(), theme->getFont(), size, (uint32_t*)&titleW, NULL);
		grect_t sr = {x + titleW + 16, tr.y, tr.w - titleW - 16, tr.h};
		uint32_t ink = ControlUtil::textColor(s, theme, disabled);
		uint32_t c = ControlUtil::withOpacity(ink, 70);
		if(theme != NULL && theme->getFont() != NULL && sr.w > 0)
			graph_draw_text_font_align(g, sr.x, sr.y, sr.w, sr.h, subtitle.c_str(),
					theme->getFont(), subSize, c, FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
	}
}
