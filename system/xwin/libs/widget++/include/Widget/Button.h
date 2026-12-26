#ifndef WIDGET_BUTTON_HH
#define WIDGET_BUTTON_HH

#include <Widget/Widget.h>

namespace Ewok {

class Button: public Widget {
protected:
	uint8_t state;
	bool selectedFlag;
	bool busyFlag;
	bool expandedFlag;
	bool hasPopupFlag;
	virtual void paintPanel(graph_t* g, XTheme* theme, const grect_t& r);
	virtual void paintDown(graph_t* g, XTheme* theme, const grect_t& r);
	virtual void paintUp(graph_t* g, XTheme* theme, const grect_t& r);
	virtual void paintDisabled(graph_t* g, XTheme* theme, const grect_t& r);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	virtual bool onMouse(xevent_t* ev);

public:
	const char* styleType() const override { return "Button"; }
	bool styleSelected() const override { return selectedFlag; }
	bool styleExpanded() const override { return expandedFlag; }
	void setSelected(bool value) { if(selectedFlag == value) return; selectedFlag = value; update(); }
	bool isSelected() const { return selectedFlag; }
	void setBusy(bool value) { if(busyFlag == value) return; busyFlag = value; update(); }
	bool isBusy() const { return busyFlag; }
	void setExpanded(bool value) { if(expandedFlag == value) return; expandedFlag = value; update(); }
	bool isExpanded() const { return expandedFlag; }
	void setHasPopup(bool value) { if(hasPopupFlag == value) return; hasPopupFlag = value; update(); }
	bool hasPopup() const { return hasPopupFlag; }
	enum {
		STATE_UP = 0,
		STATE_DOWN
	};

	Button();
};

}

#endif
