#ifndef WIDGET_TOAST_HH
#define WIDGET_TOAST_HH

#include <Widget/Container.h>
#include <Widget/Widget.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* A transient message surface. Styling is supplied with Tailwind classes;
 * clicking it or reaching the optional lifetime invokes onDismiss. */
class Toast: public Widget {
	string message;
	int lifeMs;
	int elapsedMs;
	std::function<void(Toast*)> onDismiss;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	void onTimer(uint32_t timerFPS, uint32_t timerSteps);
public:
	const char* styleType() const override { return "Toast"; }
	Toast(const string& message = "", int lifeMs = 0);

	void setMessage(const string& text);
	const string& getMessage() const { return message; }
	void setLifetime(int ms) { lifeMs = ms; }
	int getLifetime() const { return lifeMs; }
	void setOnDismiss(const std::function<void(Toast*)>& fn) { onDismiss = fn; }
	void dismiss();
};

/* Vertical stack of Toasts with a limit; push() creates and adds one. */
class ToastStack: public Container {
	int limit;
	std::function<void(Toast*)> onDismiss;
public:
	const char* styleType() const override { return "ToastStack"; }
	ToastStack(int limit = 3);
	Toast* push(const string& message, int lifeMs = 0);
	void setLimit(int value) { limit = value; }
	int getLimit() const { return limit; }
	void setOnDismiss(const std::function<void(Toast*)>& fn) { onDismiss = fn; }
};

}
#endif
