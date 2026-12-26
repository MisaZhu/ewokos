#include <Widget/Canvas.h>
using namespace Ewok;

Canvas::Canvas() {
	alpha = true;
}

void Canvas::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	if(painter)
		painter(g, theme, r);
}
