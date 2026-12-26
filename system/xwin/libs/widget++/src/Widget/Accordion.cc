#include <Widget/Accordion.h>
#include <x++/X.h>
using namespace Ewok;

AccordionItem::AccordionItem(const string& val, const string& text)
		: value(val), title(text), expandedFlag(false), headerHeight(X::hidpiSize(24)),
		  contentHeight(X::hidpiSize(80)), accordion(NULL) {
	setType(Container::VERTICAL);
	alpha = true;
	headerButton = new LabelButton(title);
	headerButton->setOnClick([this]() { requestToggle(); });
	body = new Container();
	body->setType(Container::VERTICAL);
	Container::add(headerButton);
	Container::add(body);
	sync();
}

void AccordionItem::add(Widget* child) {
	if(body != NULL)
		body->add(child);
}

void AccordionItem::setContent(Widget* child) {
	if(body == NULL)
		return;
	body->clear();
	if(child != NULL)
		body->add(child);
	sync();
}

void AccordionItem::setTitle(const string& text) {
	title = text;
	sync();
}

void AccordionItem::sync() {
	string label = title + (expandedFlag ? "  v" : "  >");
	if(headerButton != NULL)
		headerButton->setLabel(label);
	if(body != NULL)
		body->setVisible(expandedFlag);
	int h = headerHeight + (expandedFlag ? contentHeight : 0);
	setFixed(true);
	resizeTo(area.w, h);
	layout();
	update();
}

void AccordionItem::setExpanded(bool value) {
	if(expandedFlag == value)
		return;
	expandedFlag = value;
	sync();
}

void AccordionItem::requestToggle() {
	if(accordion != NULL)
		accordion->toggleItem(this);
	else
		setExpanded(!expandedFlag);
}

void AccordionItem::onResize() {
	Container::onResize();
}

Accordion::Accordion() : multiple(false) {
	setType(Container::VERTICAL);
	alpha = true;
}

void Accordion::add(Widget* child) {
	Container::add(child);
	if(child != NULL && string(child->styleType()) == "AccordionItem") {
		AccordionItem* item = static_cast<AccordionItem*>(child);
		item->accordion = this;
		items.push_back(item);
	}
}

AccordionItem* Accordion::getItem(int index) {
	if(index < 0 || index >= (int)items.size())
		return NULL;
	return items[index];
}

std::vector<string> Accordion::expandedValues() const {
	std::vector<string> out;
	for(size_t i = 0; i < items.size(); i++)
		if(items[i]->isExpanded())
			out.push_back(items[i]->getValue());
	return out;
}

void Accordion::toggleItem(AccordionItem* item) {
	bool opening = !item->isExpanded();
	if(opening && !multiple) {
		for(size_t i = 0; i < items.size(); i++)
			if(items[i] != item && items[i]->isExpanded())
				items[i]->setExpanded(false);
	}
	item->setExpanded(opening);
	layout();
	update();
	if(onChange)
		onChange(expandedValues());
}
