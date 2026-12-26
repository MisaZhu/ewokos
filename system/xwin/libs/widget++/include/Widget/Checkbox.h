#ifndef WIDGET_CHECKBOX_HH
#define WIDGET_CHECKBOX_HH

#include <Widget/Widget.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* Checked / unchecked / indeterminate checkbox with an optional label.
 * Like the NSH reference, a supplied onChange reports the requested next
 * value; when no callback is installed the checkbox updates itself. */
class Checkbox: public Widget {
	string label;
	bool checked;
	bool indeterminate;
	bool invalid;
	std::function<void(bool)> onChange;

	void requestChange();
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Checkbox"; }
	bool styleChecked() const override { return checked && !indeterminate; }
	bool styleIndeterminate() const override { return indeterminate; }

	Checkbox(const string& text = "");
	void setChecked(bool value);
	bool isChecked() const { return checked; }
	void setIndeterminate(bool value);
	bool isIndeterminate() const { return indeterminate; }
	void setInvalid(bool value) { invalid = value; update(); }
	bool isInvalid() const { return invalid; }
	void setLabel(const string& text);
	const string& getLabel() const { return label; }
	void setOnChange(const std::function<void(bool)>& fn) { onChange = fn; }
};

}
#endif
