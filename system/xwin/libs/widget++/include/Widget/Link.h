#ifndef WIDGET_LINK_HH
#define WIDGET_LINK_HH

#include <Widget/Widget.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* Pressable text link. onOpen receives href, then onPress (if set) runs. */
class Link: public Widget {
	string text;
	string href;
	string title;
	bool underline;
	bool current;
	std::function<void(const string&)> onOpen;
	std::function<void()> onPress;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Link"; }
	Link(const string& text = "", const string& href = "");

	void setText(const string& value);
	const string& getText() const { return text; }
	void setHref(const string& value);
	const string& getHref() const { return href; }
	void setTitle(const string& value) { title = value; }
	const string& getTitle() const { return title; }
	void setUnderline(bool value) { underline = value; update(); }
	void setCurrent(bool value) { current = value; update(); }
	bool isCurrent() const { return current; }
	void setOnOpen(const std::function<void(const string&)>& fn) { onOpen = fn; }
	void setOnPress(const std::function<void()>& fn) { onPress = fn; }
	void open();
};

}
#endif
