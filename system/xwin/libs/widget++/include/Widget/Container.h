#ifndef WIDGET_CONTAINER_HH
#define WIDGET_CONTAINER_HH

#include <Widget/Blank.h>
namespace Ewok {

class Container: public Blank {
	bool arranging;
	void layoutStyled();
	void layoutV();
	friend class Widget;
	friend class RootWidget;
	void pointerStyles(xevent_t* ev);
	void relayoutStyles();
	void layoutH();
	void layoutO();
protected:
	Widget* children;
	Widget* childrenEnd;
	uint32_t num;
	uint8_t type;

	void onResize();
	void onLayout();
	bool onEvent(xevent_t* ev);
	void repaint(graph_t* g, XTheme* theme);
	void doTimer(uint32_t fps, uint32_t timerSteps);
	void setAttr(const string& attr, json_var_t* value);
public:
	const char* styleType() const override { return "Container"; }
	static const uint8_t FIXED = 0;
	static const uint8_t VERTICAL = 1;
	static const uint8_t HORIZONTAL = 2;
	static const uint8_t OVERLAP = 3;

	void layout();
	void add(Widget* child);
	Widget* getChild(uint32_t id);
	Widget* getChild(const string& name);
	bool has(Widget* wd);
	void setType(uint8_t type);
	uint8_t  getType() { return type; }
	void clear();

	Container();
	virtual ~Container();
};

}

#endif