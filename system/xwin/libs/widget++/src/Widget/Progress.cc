#include <Widget/Progress.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
using namespace Ewok;

Progress::Progress(float v) : value(v), indeterminate(false) {
	if(value < 0) value = 0;
	if(value > 100) value = 100;
	alpha = true;
}

void Progress::setValue(float v) {
	if(v < 0) v = 0;
	if(v > 100) v = 100;
	if(value == v)
		return;
	value = v;
	update();
}

void Progress::setIndeterminate(bool v) {
	if(indeterminate == v)
		return;
	indeterminate = v;
	update();
}

void Progress::setIndicatorClass(const char* classes) {
	indicatorClass = classes != NULL ? classes : "";
	update();
}

void Progress::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	else if(theme != NULL
) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgDisableColor);
	}
	const Style* track = computedStyle();
	int left = ControlUtil::insetLeft(track);
	int top = ControlUtil::insetTop(track);
	int w = r.w - left - ControlUtil::insetRight(track);
	int h = r.h - top - ControlUtil::insetBottom(track);
	if(w <= 0 || h <= 0)
		return;
	Style ind{};
	bool hasInd = !indicatorClass.empty();
	if(hasInd)
		ind = resolveStyle(indicatorClass.c_str());
	RootWidget* root = getRoot();
	uint32_t fill = hasInd && ind.hasBackground ? ind.background :
		(root != NULL ? root->styleTheme()->accent : 0xff0a84ff);
	int radius = hasInd && ind.radius > 0 ? ind.radius :
		(track != NULL && track->radius > 0 ? track->radius : h / 2);
	int iw = indeterminate ? w : (int)((int64_t)w * (int)(value + 0.5f) / 100);
	if(iw <= 0)
		return;
	if(iw > w) iw = w;
	uint32_t color = ControlUtil::withOpacity(fill,
			hasInd && ind.opacity >= 0 ? ind.opacity : 100);
	if(indeterminate && !hasInd)
		color = ControlUtil::withOpacity(color, 60);
	ControlUtil::fillRound(g, r.x + left, r.y + top, iw, h, radius, color);
}
