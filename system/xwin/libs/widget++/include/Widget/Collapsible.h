#ifndef WIDGET_COLLAPSIBLE_HH
#define WIDGET_COLLAPSIBLE_HH

#include <Widget/Container.h>
#include <functional>
#include <string>

using namespace std;
namespace Ewok {

/* An expandable region: children form the always-visible header; content is
 * shown after the header when open. The application owns `open`. */
class Collapsible: public Container {
	Container* header;
	Container* content;
	bool open;
	std::function<void(bool)> onChange;
protected:
	void onResize();
public:
	const char* styleType() const override { return "Collapsible"; }
	Collapsible();
	~Collapsible();

	void add(Widget* child) override;
	void setContent(Widget* child);
	Widget* getContentFirst();
	Container* getHeader() { return header; }
	Container* getContent() { return content; }

	void setOpen(bool value);
	bool isOpen() const { return open; }
	void toggle() { setOpen(!open); }
	void setOnChange(const std::function<void(bool)>& fn) { onChange = fn; }
};

}
#endif
