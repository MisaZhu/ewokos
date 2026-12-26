#ifndef WIDGET_AVATAR_HH
#define WIDGET_AVATAR_HH

#include <Widget/Widget.h>
#include <Widget/Container.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

class Avatar: public Widget {
	string src;
	string name;
	string fallbackText;
	graph_t* image;
	bool loaded;
	std::function<void(int)> onStatusChange;
	void loadSrc();
	string initials() const;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	const char* styleType() const override { return "Avatar"; }
	Avatar(const string& name = "", const string& src = "");
	~Avatar();

	void setSrc(const string& value);
	const string& getSrc() const { return src; }
	void setImage(const char* path);
	void setName(const string& value);
	const string& getName() const { return name; }
	void setFallbackText(const string& value) { fallbackText = value; update(); }
	const string& getFallbackText() const { return fallbackText; }
	bool hasImage() const { return image != NULL; }
	void setOnStatusChange(const std::function<void(int)>& fn) { onStatusChange = fn; }
};

/* A horizontal row of avatars; Avatars beyond limit are hidden and an
 * optional overflow label reports the remaining count. */
class AvatarGroup: public Container {
	std::vector<Avatar*> avatars;
	int limit;
	int total;
	string overflowText;
	Widget* overflowLabel;
	void refresh();
public:
	const char* styleType() const override { return "AvatarGroup"; }
	AvatarGroup();
	void add(Widget* child) override;
	void setLimit(int value);
	int getLimit() const { return limit; }
	void setTotal(int value);
	int getTotal() const { return total; }
	int getOverflowCount() const;
	void setOverflowText(const char* text);
};

}
#endif
