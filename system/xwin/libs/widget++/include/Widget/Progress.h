#ifndef WIDGET_PROGRESS_HH
#define WIDGET_PROGRESS_HH

#include <Widget/Widget.h>
#include <string>

namespace Ewok {

/* Linear progress track: value is a 0..100 percentage; indicatorClass
 * styles the filled indicator inside the progress track. */
class Progress: public Widget {
	float value;
	bool indeterminate;
	string indicatorClass;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	const char* styleType() const override { return "Progress"; }
	Progress(float value = 0);
	void setValue(float value);
	float getValue() const { return value; }
	void setIndeterminate(bool value);
	bool isIndeterminate() const { return indeterminate; }
	void setIndicatorClass(const char* classes);
	const string& getIndicatorClass() const { return indicatorClass; }
};

}
#endif
