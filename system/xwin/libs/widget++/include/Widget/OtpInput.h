#ifndef WIDGET_OTP_INPUT_HH
#define WIDGET_OTP_INPUT_HH

#include <Widget/Widget.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* Fixed-length one-time-code input rendered as a row of digit boxes. */
class OtpInput: public Widget {
	int count;
	string value;
	std::function<void(const string&)> onChange;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "OtpInput"; }
	OtpInput(int count = 6, const string& value = "");

	void setCount(int value);
	int getCount() const { return count; }
	void setValue(const string& value);
	const string& getValue() const { return value; }
	void setOnChange(const std::function<void(const string&)>& fn) { onChange = fn; }
};

}
#endif
