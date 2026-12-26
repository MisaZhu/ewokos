#ifndef WIDGET_TITLEBAR_HH
#define WIDGET_TITLEBAR_HH

#include <Widget/Container.h>
#include <string>

using namespace std;
namespace Ewok {

/* Application-drawn window title bar surface with title/subtitle text.
 * Children added to it are laid out as a horizontal toolbar. */
class TitleBar: public Container {
	string title;
	string subtitle;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	const char* styleType() const override { return "TitleBar"; }
	TitleBar(const string& title = "", const string& subtitle = "");
	void setTitle(const string& value) { title = value; update(); }
	const string& getTitle() const { return title; }
	void setSubtitle(const string& value) { subtitle = value; update(); }
	const string& getSubtitle() const { return subtitle; }
};

}
#endif
