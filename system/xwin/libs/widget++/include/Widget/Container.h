#ifndef WIDGET_CONTAINER_HH
#define WIDGET_CONTAINER_HH

#include <Widget/Blank.h>
namespace Ewok {

class Container: public Blank {
	bool arranging;
	bool clipChildren;
	void layoutStyled();
	void layoutV();
	void layoutH();
	void layoutO();
	void repaintChild(graph_t* g, XTheme* theme, Widget* wd,
			const grect_t& r, const grect_t& clip, bool partial,
			const grect_t& bounds);
protected:
	friend class Widget;
	friend class RootWidget;
	void pointerStyles(xevent_t* ev);
	void relayoutStyles();
	Widget* children;
	Widget* childrenEnd;
	/* overlay layer: floating children (drop-down lists, in-window popups)
	   that take events before the regular children and paint above them,
	   but never participate in layout */
	Widget* overlays;
	Widget* overlaysEnd;
	uint32_t num;
	uint8_t type;

	void onResize();
	virtual void onLayout();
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
	virtual void add(Widget* child);
	/* restrict descendant painting to this container's own rect (used by
	   scrolling viewports so scrolled-out content is clipped) */
	void setClipChildren(bool value) { clipChildren = value; }
	/* float a child above everything else without touching the layout;
	   it receives events before the regular children (last added first) */
	void addOverlay(Widget* child);
	/* unlink an overlay without deleting it (the caller owns it) */
	void removeOverlay(Widget* child);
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