#ifndef WIDGET_TOGGLE_HH
#define WIDGET_TOGGLE_HH

#include <Widget/Container.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

class ToggleGroup;

/* Pressable two-state button. A supplied onChange receives the requested
 * next value; without one the button updates its own pressed state. */
class Toggle: public Widget {
	friend class ToggleGroup;
	string label;
	bool pressed;
	ToggleGroup* group;
	std::function<void(bool)> onChange;

	void requestChange();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Toggle"; }
	bool stylePressed() const override { return pressed; }

	Toggle(const string& text = "");
	void setPressed(bool value);
	bool isPressed() const { return pressed; }
	void setLabel(const string& text);
	const string& getLabel() const { return label; }
	void setOnChange(const std::function<void(bool)>& fn) { onChange = fn; }
};

class ToggleGroup: public Container {
	std::vector<Toggle*> items;
	bool exclusive;
	std::function<void(Toggle*, bool)> onChange;
public:
	const char* styleType() const override { return "ToggleGroup"; }
	ToggleGroup();
	void add(Widget* child) override;
	void setExclusive(bool value) { exclusive = value; }
	bool isExclusive() const { return exclusive; }
	void setOnChange(const std::function<void(Toggle*, bool)>& fn) { onChange = fn; }
	void clearOthers(Toggle* except);
	void notifyChanged(Toggle* item, bool next);
	uint32_t size() const { return (uint32_t)items.size(); }
	Toggle* getItem(int index);
};

}
#endif
