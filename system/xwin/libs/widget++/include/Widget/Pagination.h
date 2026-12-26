#ifndef WIDGET_PAGINATION_HH
#define WIDGET_PAGINATION_HH

#include <Widget/Widget.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

/* Page switcher with previous/next controls and numbered pages. */
class Pagination: public Widget {
	int page;
	int pages;
	int siblings;
	std::function<void(int)> onChange;
	struct Item { string text; int target; bool gap; };
	void buildItems(std::vector<Item>& out) const;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
	bool onMouse(xevent_t* ev);
	bool onIM(xevent_t* ev);
public:
	const char* styleType() const override { return "Pagination"; }
	Pagination(int pages = 1, int page = 1);

	void setPages(int count);
	int getPages() const { return pages; }
	void setPage(int value, bool notify = false);
	int getPage() const { return page; }
	void setSiblings(int value) { siblings = value; update(); }
	void setOnChange(const std::function<void(int)>& fn) { onChange = fn; }
};

}
#endif
