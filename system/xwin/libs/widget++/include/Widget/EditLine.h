#ifndef WIDGET_EDIT_LINE_HH
#define WIDGET_EDIT_LINE_HH

#include <Widget/Widget.h>
#include <Widget/WidgetWin.h>
#include <string>
#include <functional>

using namespace std;
namespace Ewok {

typedef void (*InputFuncT)(Widget* wd, uint32_t input, void* arg);

class EditLine: public Widget {
	bool showXIM;
	string placeholder;
	bool readonlyFlag;
	bool masked;
	int maxLength;
	std::function<void(const string&)> onChange;
	std::function<void(const string&)> onSubmit;
protected:
	void* onInputFuncArg;
	InputFuncT onInputFunc;

	uint32_t curTimerCounter;
	bool showCur;
	string content;
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onIM(xevent_t* ev);

	virtual void onInput(uint32_t key);
	void onTimer(uint32_t timerFPS, uint32_t timerSteps);
	bool onMouse(xevent_t* ev);
public:
	void setOnInputFunc(InputFuncT func, void* arg);

	const string& getContent() { return content; }
	void setContent(const string& content);
	void setPlaceholder(const string& text);
	const string& getPlaceholder() const { return placeholder; }
	void setReadonly(bool value) { readonlyFlag = value; update(); }
	bool isReadonly() const { return readonlyFlag; }
	void setMasked(bool value) { masked = value; update(); }
	bool isMasked() const { return masked; }
	void setMaxLength(int value) { maxLength = value; update(); }
	int getMaxLength() const { return maxLength; }
	void setOnChange(const std::function<void(const string&)>& fn) { onChange = fn; }
	void setOnSubmit(const std::function<void(const string&)>& fn) { onSubmit = fn; }
	void submit() { if(onSubmit) onSubmit(content); }
	const char* styleType() const override { return "Input"; }

	EditLine();
};

}

#endif
