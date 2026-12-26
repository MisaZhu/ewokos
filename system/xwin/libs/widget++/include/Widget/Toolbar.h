#ifndef WIDGET_TOOLBAR_HH
#define WIDGET_TOOLBAR_HH

#include <Widget/Container.h>

namespace Ewok {

class Toolbar: public Container {
public:
	const char* styleType() const override { return "Toolbar"; }
	Toolbar();
};

class ToolbarGroup: public Container {
public:
	const char* styleType() const override { return "ToolbarGroup"; }
	ToolbarGroup();
};

class ToolbarSeparator: public Widget {
	bool horizontal;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	const char* styleType() const override { return "ToolbarSeparator"; }
	ToolbarSeparator(bool horizontal = false);
};

}
#endif
