#ifndef WIDGET_TABS_HH
#define WIDGET_TABS_HH

#include <Widget/Container.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

class Tabs;

class Tab: public Widget {
	friend class Tabs;
	string label;
	bool selectedFlag;
	Tabs* tabs;
	std::function<void()> onPress;

	void requestPress();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Tab"; }
	bool styleSelected() const override { return selectedFlag; }

	Tab(const string& text = "");
	void setSelected(bool value);
	bool isSelected() const { return selectedFlag; }
	void setLabel(const string& text);
	const string& getLabel() const { return label; }
	void setOnPress(const std::function<void()>& fn) { onPress = fn; }
};

/* A row/column of Tab children. Clicking a tab notifies onChange with the
 * tab index; without onChange the group updates selected state itself. */
class Tabs: public Container {
	std::vector<Tab*> items;
	int selectedIndex;
	std::function<void(int)> onChange;
public:
	const char* styleType() const override { return "Tabs"; }
	Tabs();

	void add(Widget* child) override;
	void setSelected(int index);
	int getSelected() const { return selectedIndex; }
	uint32_t size() const { return (uint32_t)items.size(); }
	Tab* getTab(int index);
	void notifyTab(Tab* tab);
	void moveFocus(Tab* from, int direction);
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
};

}
#endif
