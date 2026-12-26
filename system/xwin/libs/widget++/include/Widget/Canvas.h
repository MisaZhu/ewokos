#ifndef WIDGET_CANVAS_HH
#define WIDGET_CANVAS_HH

#include <Widget/Widget.h>
#include <functional>
#include <string>

namespace Ewok {

/* Custom-painted surface: the supplied painter runs after Tailwind background
 * painting and after child rendering is handled by subclasses if desired. */
class Canvas: public Widget {
	std::function<void(graph_t*, XTheme*, const grect_t&)> painter;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	const char* styleType() const override { return "Canvas"; }
	Canvas();
	void setPainter(const std::function<void(graph_t*, XTheme*, const grect_t&)>& fn) { painter = fn; update(); }
	bool hasPainter() const { return (bool)painter; }
};

}
#endif
