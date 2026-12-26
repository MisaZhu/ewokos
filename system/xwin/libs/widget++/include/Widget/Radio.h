#ifndef WIDGET_RADIO_HH
#define WIDGET_RADIO_HH

#include <Widget/Container.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

class RadioGroup;

class Radio: public Widget {
	friend class RadioGroup;
	string label;
	bool checked;
	RadioGroup* group;
	std::function<void(bool)> onChange;

	void requestSelect();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Radio"; }
	bool styleChecked() const override { return checked; }

	Radio(const string& text = "");
	void setChecked(bool value);
	bool isChecked() const { return checked; }
	void setLabel(const string& text);
	const string& getLabel() const { return label; }
	void setOnChange(const std::function<void(bool)>& fn) { onChange = fn; }
};

/* A group of Radio children where at most one item is selected. */
class RadioGroup: public Container {
	std::vector<Radio*> radios;
	bool horizontal;
	std::function<void(int)> onChange;
protected:
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "RadioGroup"; }
	RadioGroup();

	void add(Widget* child) override;
	void setAxis(bool horizontal);
	bool isHorizontal() const { return horizontal; }

	/* Programmatic selection; does not invoke onChange. */
	void setSelected(int index);
	int getSelected();
	uint32_t size() const { return (uint32_t)radios.size(); }
	Radio* getRadio(int index);
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
	void notifyChanged(Radio* radio);
};

}
#endif
