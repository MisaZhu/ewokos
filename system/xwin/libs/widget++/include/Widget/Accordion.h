#ifndef WIDGET_ACCORDION_HH
#define WIDGET_ACCORDION_HH

#include <Widget/Container.h>
#include <Widget/LabelButton.h>
#include <functional>
#include <string>
#include <vector>

using namespace std;
namespace Ewok {

class Accordion;

class AccordionItem: public Container {
	friend class Accordion;
	string value;
	string title;
	bool expandedFlag;
	int headerHeight;
	int contentHeight;
	LabelButton* headerButton;
	Container* body;
	Accordion* accordion;

	void sync();
	void requestToggle();
protected:
	void onResize();
public:
	const char* styleType() const override { return "AccordionItem"; }
	bool styleExpanded() const override { return expandedFlag; }

	AccordionItem(const string& value = "", const string& title = "");
	void add(Widget* child) override;
	void setContent(Widget* child);
	void setTitle(const string& text);
	const string& getTitle() const { return title; }
	void setValue(const string& v) { value = v; }
	const string& getValue() const { return value; }
	void setExpanded(bool value);
	bool isExpanded() const { return expandedFlag; }
	void setHeaderHeight(int h) { headerHeight = h > 0 ? h : 1; sync(); }
	void setContentHeight(int h) { contentHeight = h > 0 ? h : 0; sync(); }
	Widget* getHeaderButton() const { return headerButton; }
	Container* getBody() const { return body; }
};

class Accordion: public Container {
	std::vector<AccordionItem*> items;
	bool multiple;
	std::function<void(const std::vector<string>&)> onChange;
	std::vector<string> expandedValues() const;
public:
	const char* styleType() const override { return "Accordion"; }
	Accordion();

	void add(Widget* child) override;
	void setMultiple(bool value) { multiple = value; }
	bool isMultiple() const { return multiple; }
	void toggleItem(AccordionItem* item);
	void setOnChange(const std::function<void(const std::vector<string>&)>& fn) { onChange = fn; }
	uint32_t size() const { return (uint32_t)items.size(); }
	AccordionItem* getItem(int index);
	std::vector<string> getExpandedValues() const { return expandedValues(); }
};

}
#endif
