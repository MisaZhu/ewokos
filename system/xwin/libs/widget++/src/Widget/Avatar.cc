#include <Widget/Avatar.h>
#include <Widget/Label.h>
#include <Widget/ControlUtil.h>
#include <Widget/RootWidget.h>
#include <x++/X.h>
#include <graph/graph_image.h>
#include <string.h>
using namespace Ewok;

Avatar::Avatar(const string& n, const string& s) : src(s), name(n), image(NULL), loaded(false) {
	alpha = true;
	loadSrc();
}

Avatar::~Avatar() {
	if(image != NULL)
		graph_free(image);
}

void Avatar::loadSrc() {
	if(image != NULL) {
		graph_free(image);
		image = NULL;
	}
	loaded = false;
	if(!src.empty()) {
		image = graph_image_new(X::getResFullName(src.c_str()).c_str());
		loaded = image != NULL;
	}
	int status = src.empty() ? 0 : (loaded ? 2 : 3);
	if(onStatusChange)
		onStatusChange(status);
}

void Avatar::setSrc(const string& value) {
	if(src == value)
		return;
	src = value;
	loadSrc();
	update();
}

void Avatar::setImage(const char* path) {
	setSrc(path != NULL ? path : "");
}

void Avatar::setName(const string& value) {
	name = value;
	update();
}

string Avatar::initials() const {
	if(!fallbackText.empty())
		return fallbackText;
	if(name.empty())
		return string();
	unsigned char c = (unsigned char)name[0];
	if(c < 0x80) {
		string out;
		char ch = (char)c;
		if(ch >= 'a' && ch <= 'z')
			ch = ch - 'a' + 'A';
		out += ch;
		return out;
	}
	int len = 1;
	if((c & 0xe0) == 0xc0) len = 2;
	else if((c & 0xf0) == 0xe0) len = 3;
	else if((c & 0xf8) == 0xf0) len = 4;
	if(len > (int)name.size()) len = (int)name.size();
	return name.substr(0, len);
}

void Avatar::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	if(hasStyle())
		paintStyle(g, theme, r, false);
	const Style* s = computedStyle();
	RootWidget* root = getRoot();
	uint32_t bg = (s != NULL && s->hasBackground) ? s->background :
		(root != NULL ? root->styleTheme()->accent : 0xff0a84ff);
	uint32_t fg = (s != NULL && s->hasColor) ? s->color :
		(root != NULL ? root->styleTheme()->onAccent : 0xffffffff);
	int radius = (s != NULL && s->radius > 0) ? s->radius : (r.w < r.h ? r.w : r.h) / 2;
	if(s == NULL || !s->hasBackground) {
		ControlUtil::fillRound(g, r.x, r.y, r.w, r.h, radius, bg);
	}
	if(image != NULL)
		graph_blt_alpha(image, 0, 0, image->w, image->h, g, r.x, r.y, r.w, r.h, 0xff);
	else {
		string text = initials();
		if(!text.empty()) {
			Style tmp{};
			int size = ControlUtil::fontSize(s, theme);
			tmp.hasColor = true;
			tmp.color = fg;
			tmp.fontSize = size;
			tmp.opacity = 100;
			ControlUtil::drawText(g, theme, r, text.c_str(), &tmp,
					FONT_ALIGN_CENTER, disabled);
		}
	}
}

AvatarGroup::AvatarGroup() : limit(0), total(0), overflowLabel(NULL) {
	setType(Container::HORIZONTAL);
	alpha = true;
}

void AvatarGroup::add(Widget* child) {
	Container::add(child);
	if(child != NULL && strcmp(child->styleType(), "Avatar") == 0)
		avatars.push_back(static_cast<Avatar*>(child));
	refresh();
}

void AvatarGroup::setLimit(int value) {
	limit = value;
	refresh();
}

void AvatarGroup::setTotal(int value) {
	total = value;
	refresh();
}

int AvatarGroup::getOverflowCount() const {
	int shown = (int)avatars.size();
	if(limit > 0 && shown > limit)
		shown = limit;
	int all = total > 0 ? total : (int)avatars.size();
	int left = all - shown;
	return left > 0 ? left : 0;
}

void AvatarGroup::setOverflowText(const char* text) {
	overflowText = text != NULL ? text : "";
	refresh();
}

void AvatarGroup::refresh() {
	for(uint32_t i = 0; i < avatars.size(); i++) {
		bool show = limit <= 0 || (int)i < limit;
		avatars[i]->setVisible(show);
	}
	if(overflowText.empty()) {
		if(overflowLabel != NULL)
			overflowLabel->hide();
		return;
	}
	if(overflowLabel == NULL) {
		Label* l = new Label(overflowText);
		overflowLabel = l;
		Container::add(overflowLabel);
	}
	((Label*)overflowLabel)->setLabel(overflowText);
	overflowLabel->setVisible(getOverflowCount() > 0);
	layout();
	update();
}
