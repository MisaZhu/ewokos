#include <Widget/Widget.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>
#include <x++/X.h>

namespace Ewok {

Widget::Widget(void)  { 
	dirty = true;
	fixed = false;
	alpha = false;
	father = NULL;
	next = NULL;
	prev = NULL;
	area = {0, 0, 0, 0};
	marginH = 0;
	marginV = 0;
	id = 0;
	beContainer = false;
	beRoot = false;
	beCanvasOwner = false;
	disabled = false;
	themePrivate = NULL;
	visible = true;

	onEventFunc = NULL;
	onEventFuncArg = NULL;
}

Widget::~Widget(void)  { 
	if(themePrivate != NULL)
		delete themePrivate;
}

void Widget::setAttr(const string& attr, json_var_t*value) {
	if(attr == "id") {
		setID(json_var_get_int(value));
	}
	else if(attr == "name") {
		setName(json_var_get_str(value));
	}
	else if(attr == "marginH") {
		setMarginH(X::hidpiSize(json_var_get_int(value)));
	}
	else if(attr == "marginV") {
		setMarginV(X::hidpiSize(json_var_get_int(value)));
	}
	else if(attr == "w") {
		fix(X::hidpiSize(json_var_get_int(value)), area.h);
	}
	else if(attr == "h") {
		fix(area.w, X::hidpiSize(json_var_get_int(value)));
	}
	else if(attr == "alpha") {
		setAlpha(json_var_get_int(value));
	}
}

json_var_t* Widget::getAttr(const string& attr) {
	if(attr == "id") {
		return json_var_new_int(id);
	}
	else if(attr == "name") {
		return json_var_new_str(name.c_str());
	}
	else if(attr == "marginH") {
		return json_var_new_int(marginH);
	}
	else if(attr == "marginV") {
		return json_var_new_int(marginV);
	}
	else if(attr == "w") {
		return json_var_new_int(area.w);
	}
	else if(attr == "h") {
		return json_var_new_int(area.h);
	}
	else if(attr == "alpha") {
		return json_var_new_bool(alpha);
	}
	return NULL;
}

void Widget::dupTheme(XTheme* theme)  {
	if(themePrivate != NULL)
		delete themePrivate;
	themePrivate = XTheme::dup(theme); 
	update();
}

bool Widget::onMouse(xevent_t* ev) {
	return false;
}

bool Widget::onIM(xevent_t* ev) {
	return false;
}

bool Widget::onTouch(xevent_t* ev) {
	return false;
}

void Widget::doTimer(uint32_t fps, uint32_t timerSteps) {
	onTimer(fps, timerSteps);
}

void Widget::setEventFunc(WidgetEventFuncT func, void* arg) {
	onEventFunc = func;
	onEventFuncArg = arg;
}

bool Widget::onEvent(xevent_t* ev) { 
	if(!visible)
		return false;

	bool ret = false;
	if(ev->type == XEVT_MOUSE) {
		grect_t r = getScreenArea();
		if(ev->value.mouse.x > r.x && ev->value.mouse.x < (r.x+r.w) &&
				ev->value.mouse.y > r.y && ev->value.mouse.y < (r.y+r.h)) {
			if(ev->state == MOUSE_STATE_DOWN) {
				getRoot()->drag(this);
				ret = true;
			}
			if(!disabled && 
					ev->state != MOUSE_STATE_UP &&
					ev->state != MOUSE_STATE_DRAG) {
				if(onEventFunc != NULL)
					onEventFunc(this, ev, onEventFuncArg);
				return onMouse(ev);
			}
		}
		if(!disabled && 
				(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_DRAG) &&
				getRoot()->getDraged() == this) {
			if(onEventFunc != NULL)
				onEventFunc(this, ev, onEventFuncArg);
			return onMouse(ev);
		}
	}
	else if(!disabled &&
			ev->type == XEVT_IM && getRoot()->getFocused() == this) {
		if(onEventFunc != NULL)
			onEventFunc(this, ev, onEventFuncArg);
		return onIM(ev);
	}
	else if(!disabled && ev->type == XEVT_TOUCH_MT) {
		/* a frame nobody owns yet is offered by position: the widget under
		   its first live contact takes it (frames of an owned gesture never
		   get here, see RootWidget::sendEvent). onEventFunc stays out of it:
		   those callbacks read ev->state as a mouse/IM state. */
		int32_t num = ev->state;
		if(num > X_TOUCH_MAX)
			num = X_TOUCH_MAX;
		for(int32_t i = 0; i < num; i++) {
			const touch_evt_t* t = &ev->value.touch.touchs[i];
			if(t->state == TOUCH_STATE_RELEASE)
				continue;
			grect_t r = getScreenArea();
			if(t->x > r.x && t->x < (r.x+r.w) &&
					t->y > r.y && t->y < (r.y+r.h) && onTouch(ev)) {
				getRoot()->touch(this);
				return true;
			}
			break;
		}
	}
	return ret; 
}

Container* Widget::getRootContainer(void) {
	if(father == NULL) {
		return NULL;
	}

	Container* wd = father;
	while(wd != NULL && wd->father != NULL)
		wd = wd->father;
	if(wd == NULL)
		return NULL;
	return wd;
}

RootWidget* Widget::getRoot(void) {
	Container* wd = getRootContainer();
	if(wd == NULL || wd->isRoot() == false) {
		return NULL;
	}
	return (RootWidget*)wd;
}

WidgetWin* Widget::getWin(void) {
	RootWidget* root = getRoot();
	if(root == NULL)
		return NULL;
	return root->getWin();
}

void Widget::setAlpha(bool alpha) {
	this->alpha = alpha;
	WidgetWin* win = getWin();
	if(win == NULL)
		return;

	if(win->getRoot() == this) {
		win->setAlpha(alpha);
	}
}

void Widget::repaint(graph_t* g, XTheme* theme) {
	if(!dirty || !visible)
		return;
	if(this->themePrivate != NULL)
		theme = this->themePrivate;

	if(color_a(theme->basic.bgColor) != 0xff)
		setAlpha(true);

	grect_t r = getRootArea();
	if(r.w <= 0 || r.h <= 0) {
		dirty = false;
		return;
	}

	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint() && !root->isDmgFull()) {
		grect_t clip = r;
		if(!root->hasDamage() || !grect_insect(&root->getDamage(), &clip)) {
			/* outside the damage: stay dirty for a frame that covers it */
			return;
		}
		graph_set_clip(g, clip.x, clip.y, clip.w, clip.h);
		/* the container restores its own surface beneath a dirty opaque
		 * child before calling us (Container::repaint), so ink-only widgets
		 * don't ghost; widgets that manage their own canvas (ConsoleWidget)
		 * override repaint. */
		onRepaint(g, theme, r);
		dirty = false;
		return;
	}

	graph_set_clip(g, r.x, r.y, r.w, r.h);
	onRepaint(g, theme, r);
	dirty = false;
}

void Widget::update() {
	dirty = true;
	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint()) {
		/* damage-rect mode: only this widget's area is damaged; the parent
		 * background under a translucent child is static, no propagation */
		root->addDamage(getRootArea(false));
		return;
	}
	if(father != NULL) {
		if(isAlpha())
			father->update();
	}

	if(root != NULL) {
		/*full mode paints only dirty widgets too, so the union of updated
		  rects is exactly what changes on the canvas: record it so the
		  compositor can shrink its recomposite to the band instead of
		  redrawing the whole frame on every press/hover*/
		root->addDamage(getRootArea(false));
		root->refresh();
	}
}

void Widget::update(const grect_t& sub) {
	RootWidget* root = getRoot();
	if(root == NULL || !root->isPartialRepaint()) {
		update();
		return;
	}
	dirty = true;
	gpos_t pos = getRootPos();
	grect_t r = {pos.x + sub.x, pos.y + sub.y, sub.w, sub.h};
	root->addDamage(r);
}

void Widget::disable() {
	disabled = true;
	update();
}

void Widget::enable() {
	disabled = false;
	update();
}

bool Widget::focused() {
	RootWidget* root = getRoot();
	if(root == NULL)
		return false;	
	return this == root->getFocused();
}

gsize_t Widget::getMinSize(void) {
	gsize_t sz = { marginH*2, marginV*2 };
	return sz;
}

void Widget::fix(uint32_t w, uint32_t h) {
	setFixed(true);
	resizeTo(w, h);
}

void Widget::fix(const gsize_t& size) {
	fix(size.w, size.h);
}

void Widget::resizeTo(int w, int h) {
	/*clamp before the no-op check: a negative request that clamps to the
	  current size must early-return too, otherwise onResize + father
	  layout re-run forever on degenerate (too small) layouts*/
	if(w < 0)
		w = 0;
	if(h < 0)
		h = 0;
	if(area.w == w && area.h == h)
		return;

	area.w = w;
	area.h = h;
	onResize();
	update();
	if(father != NULL) {
		father->layout();
		father->update();
	}
	/* layout moved siblings: the whole window must redraw */
	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint())
		root->markFull();
}

void Widget::resize(int dw, int dh) {
	resizeTo(area.w + dw, area.h + dh);
}

void Widget::show() {
	if(visible)
		return;
	visible = true;
	if(father != NULL) {
		father->layout();
		father->update();
	}
	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint())
		root->markFull();
}

void Widget::hide() {
	if(!visible)
		return;
	visible = false;
	if(father != NULL) {
		father->layout();
		father->update();
	}
	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint())
		root->markFull();
}

void Widget::moveTo(int x, int y) {
	if(area.x == x && area.y == y)
		return;
	area.x = x;
	area.y = y;
	onMove();
	if(father != NULL) {
		father->layout();
		father->update();
	}
	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint())
		root->markFull();
}

void Widget::move(int dx, int dy) {
	moveTo(area.x + dx, area.y + dy);
}

void Widget::setArea(int x, int y, int w, int h) {
	resizeTo(w, h);
	moveTo(x, y);
}

gpos_t Widget::getRootPos(int32_t x, int32_t y) {
	gpos_t pos = {area.x+x, area.y+y};
	Widget* wd = father;
	while(wd != NULL) {
		pos.x += wd->area.x;
		pos.y += wd->area.y;
		wd = wd->father;
	}
	return pos;
}

gpos_t Widget::getScreenPos(int32_t x, int32_t y) {
	gpos_t pos = getRootPos(x, y);
	RootWidget*  root = getRoot();
	if(root == NULL)
		return pos;

	WidgetWin* win = root->getWin();
	if(win == NULL)
		return pos;

	xwin_t* cwin = win->getCWin();
	if(cwin == NULL || cwin->xinfo == NULL)
		return pos;

	pos.x += cwin->xinfo->wsr.x;
	pos.y += cwin->xinfo->wsr.y;
	return pos;
}

gpos_t Widget::getInsidePos(int32_t screenX, int32_t screenY) {
	gpos_t ret;
	gpos_t pos = getScreenPos();
	ret.x = screenX - pos.x;
	ret.y = screenY - pos.y;
	return ret;
}

grect_t Widget::getRootArea(bool margin) {
	gpos_t pos = getRootPos();
	if(margin)
		return {pos.x+marginH, pos.y+marginV, area.w-marginH*2, area.h-marginV*2};
	return {pos.x, pos.y, area.w, area.h};
}

grect_t Widget::getScreenArea(bool margin) {
	gpos_t pos = getScreenPos();
	if(margin)
		return {pos.x+marginH, pos.y+marginV, area.w-marginH*2, area.h-marginV*2};
	return {pos.x, pos.y, area.w, area.h};
}

}
