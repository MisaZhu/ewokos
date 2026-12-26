#include <Widget/Collapsible.h>
using namespace Ewok;

Collapsible::Collapsible() : open(false) {
	setType(Container::VERTICAL);
	alpha = true;
	header = new Container();
	header->setType(Container::VERTICAL);
	content = new Container();
	content->setType(Container::VERTICAL);
	Container::add(header);
	Container::add(content);
	content->hide();
}

Collapsible::~Collapsible() {
}

void Collapsible::add(Widget* child) {
	if(header != NULL)
		header->add(child);
}

void Collapsible::setContent(Widget* child) {
	if(content == NULL)
		return;
	content->clear();
	if(child != NULL)
		content->add(child);
	content->setVisible(open);
	layout();
	update();
}

Widget* Collapsible::getContentFirst() {
	return content != NULL ? content->getChild(0) : NULL;
}

void Collapsible::setOpen(bool value) {
	if(open == value)
		return;
	open = value;
	if(content != NULL) {
		content->setVisible(open);
		layout();
	}
	update();
	if(onChange)
		onChange(open);
}

void Collapsible::onResize() {
	Container::onResize();
}
