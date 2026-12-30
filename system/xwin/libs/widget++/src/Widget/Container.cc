#include <Widget/Container.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>

namespace Ewok {

void Container::layoutV() {
	int asize = area.h;
	int anum = 0;
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->visible) {
			if(wd->fixed)
				asize -= wd->area.h;
			else
				anum++;
		}
		wd = wd->next;
	}
	if(asize < 0)
		asize = 0;
	else if(anum > 0)
		asize = (float)asize / (float)anum;

	wd = children;
	int h = 0;
	while(wd != NULL) {
		if(wd->visible) {
			int wh = asize;
			if(wd->fixed)
				wh = wd->area.h;
			wd->setArea(0, h, area.w, wh);
			h += wh;//wd->area.h;
		}
		wd = wd->next;
	}
}

void  Container::layoutH() {
	int asize = area.w;
	int anum = 0;
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->visible) {
			if(wd->fixed)
				asize -= wd->area.w;
			else
				anum++;
		}
		wd = wd->next;
	}
	if(asize < 0)
		asize = 0;
	else if(anum > 0)
		asize = (float)asize / (float)anum;

	wd = children;
	int w = 0;
	while(wd != NULL) {
		if(wd->visible) {
			int ww = asize;
			if(wd->fixed)
				ww = wd->area.w;
			wd->setArea(w, 0, ww, area.h);
			w += wd->area.w;
		}
		wd = wd->next;
	}
}

void  Container::layoutO() {
	Widget* wd = children;
	while(wd != NULL) {
		wd->setArea(0, 0, area.w, area.h);
		wd = wd->next;
	}
}

bool  Container::has(Widget* w) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd == w)
			return true;
		if(wd->isContainer() && ((Container*)wd)->has(w))
			return true;
		wd = wd->next;
	}
	wd = overlays;
	while(wd != NULL) {
		if(wd == w)
			return true;
		if(wd->isContainer() && ((Container*)wd)->has(w))
			return true;
		wd = wd->next;
	}
	return false;
}

void  Container::onLayout() {
}

void  Container::layout() {
	if(area.w <= 0 || area.h <= 0) {
		return;
	}

	if(type == FIXED) {
		onLayout();
		return;
	}
	if(type == VERTICAL)
		layoutV();
	else if(type == HORIZONTAL)
		layoutH();
	else if(type == OVERLAP)
		layoutO();
	onLayout();
}

void  Container::onResize() { 
	layout();
	/* overlays own their area but may anchor to it (drop-down lists clamp
	   to the workspace): let them react to the container's new size */
	Widget* wd = overlays;
	while(wd != NULL) {
		wd->onResize();
		wd = wd->next;
	}
}

bool  Container::onEvent(xevent_t* ev) {
	if(!visible || disabled)
		return false;
	/* overlays float above everything: they get the event first */
	Widget* wd = overlaysEnd;
	while(wd != NULL) {
		if(wd->onEvent(ev)) {
			return true;
		}
		wd = wd->prev;
	}
	wd = childrenEnd;
	while(wd != NULL) {
		if(wd->onEvent(ev)) {
			return true;
		}
		wd = wd->prev;
	}
	return false;
}

void  Container::add(Widget* child) {
	child->father = this;
	if(childrenEnd != NULL) {
		childrenEnd->next = child;
		child->prev = childrenEnd;
	}
	else
		children = child;
	childrenEnd = child;
	num++;
	child->onAdd();

	layout();
}

void  Container::addOverlay(Widget* child) {
	child->father = this;
	if(overlaysEnd != NULL) {
		overlaysEnd->next = child;
		child->prev = overlaysEnd;
	}
	else
		overlays = child;
	overlaysEnd = child;
	child->onAdd();
	/* no layout(): an overlay owns its area, the regular children keep theirs */
	update();
}

void  Container::removeOverlay(Widget* child) {
	if(child == NULL || child->father != this)
		return;
	if(child->prev != NULL)
		child->prev->next = child->next;
	else
		overlays = child->next;
	if(child->next != NULL)
		child->next->prev = child->prev;
	else
		overlaysEnd = child->prev;
	child->next = NULL;
	child->prev = NULL;
	child->father = NULL;

	RootWidget* root = getRoot();
	if(root != NULL) {
		root->release(child);
		if(root->isPartialRepaint())
			root->markFull();
	}
	update();
}

void  Container::doTimer(uint32_t fps, uint32_t timerSteps) {
	Widget::doTimer(fps, timerSteps);

	Widget* wd = children;
	while(wd != NULL) {
		wd->doTimer(fps, timerSteps);
		wd = wd->next;
	}
	wd = overlays;
	while(wd != NULL) {
		wd->doTimer(fps, timerSteps);
		wd = wd->next;
	}
}

void Container::repaintChild(graph_t* g, XTheme* theme, Widget* wd,
		const grect_t& r, const grect_t& clip, bool partial) {
	if(dirty)
		wd->dirty = true;
	bool doRepaint = true;
	if(partial) {
		grect_t wa = wd->getRootArea(false);
		doRepaint = (wd->isVisible() && grect_insect(&clip, &wa));
	}
	if(doRepaint) {
		/* a child-only update leaves our surface beneath it stale:
		   opaque widgets that don't cover their whole rect (rounded
		   corners, ink-only draws) would repaint over old pixels.
		   Restore our own background clipped to the child first, so
		   the surface stays owned by whoever paints it, not guessed
		   by the child. Alpha children dirty us on update (legacy
		   propagation); canvas owners (ConsoleWidget) keep persistent
		   pixels a scroll self-blit reads and must never be wiped. */
		if(!dirty && !wd->isAlpha() && !wd->isCanvasOwner() &&
				wd->isDirty() && wd->isVisible()) {
			grect_t wa = wd->getRootArea(false);
			graph_set_clip(g, wa.x, wa.y, wa.w, wa.h);
			onRepaint(g, theme, r);
		}
		wd->repaint(g, theme);
	}
}

void  Container::repaint(graph_t* g, XTheme* theme) {
	if(!visible)
		return;
	if(this->themePrivate != NULL)
		theme = this->themePrivate;
	else if(theme == NULL) {
		WidgetWin* win = getWin();
		if(win != NULL)
			theme = win->getTheme();
	}
	if(g == NULL || theme == NULL)
		return;

	RootWidget* root = getRoot();
	bool partial = (root != NULL && root->isPartialRepaint() && !root->isDmgFull());
	grect_t r = getRootArea();
	grect_t clip = r;
	if(partial) {
		if(!root->hasDamage() || !grect_insect(&root->getDamage(), &clip))
			return;   /* outside the damage: stay dirty for a later frame */
	}

	if(dirty) {
		graph_set_clip(g, clip.x, clip.y, clip.w, clip.h);
		onRepaint(g, theme, r);
	}

	Widget* wd = children;
	while(wd != NULL) {
		repaintChild(g, theme, wd, r, clip, partial);
		wd = wd->next;
	}
	/* overlays paint above every regular child, in add order. A regular
	   child that repaints while an overlay is open (e.g. a blinking
	   EditLine under a ComboBox list) would otherwise draw over the
	   overlay, because only dirty widgets repaint and the overlay itself
	   was not dirtied; always repaint visible overlays on top. */
	wd = overlays;
	while(wd != NULL) {
		if(wd->isVisible())
			wd->dirty = true;
		repaintChild(g, theme, wd, r, clip, partial);
		wd = wd->next;
	}
	dirty = false;
}

Widget* Container::getChild(uint32_t id) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->id != 0 && wd->id == id)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(id);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	wd = overlays;
	while(wd != NULL) {
		if(wd->id != 0 && wd->id == id)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(id);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	return NULL;
}

Widget* Container::getChild(const string& name) {
	Widget* wd = children;
	while(wd != NULL) {
		if(wd->name == name)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(name);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	wd = overlays;
	while(wd != NULL) {
		if(wd->name == name)
			return wd;

		if(wd->isContainer()) {
			Widget* w = ((Container*)wd)->getChild(name);
			if(w != NULL)
				return w;
		}
		wd = wd->next;
	}
	return NULL;
}

Container::Container() {
	beContainer = true;
	children = NULL;
	childrenEnd = NULL;
	overlays = NULL;
	overlaysEnd = NULL;
	type = HORIZONTAL;
	alpha = true;
	num = 0;
}

void  Container::setType(uint8_t type) {
	this->type = type;
	layout();
}

void Container::setAttr(const string& attr, json_var_t*value) {
	Widget::setAttr(attr, value);
	if(attr == "layout") {
		string str = json_var_get_str(value);
		if(str == "horizontal")
			setType(HORIZONTAL);
		else if(str == "verticle")
			setType(VERTICAL);
		else if(str == "fixed")
			setType(FIXED);
		else if(str == "overlap")
			setType(OVERLAP);
	}
}

void  Container::clear() {
	RootWidget* root = getRoot();
	Widget* wd = children;
	while(wd != NULL) {
		Widget* next = wd->next;
		if(root != NULL)
			root->release(wd);
		delete wd;
		wd = next;
	}
	children = NULL;
	childrenEnd = NULL;
	num = 0;
	/* overlays outlive their owners only if nobody unlinked them first
	   (a ComboBox destructor removes its own popup); drop the rest */
	wd = overlays;
	while(wd != NULL) {
		Widget* next = wd->next;
		if(root != NULL)
			root->release(wd);
		delete wd;
		wd = next;
	}
	overlays = NULL;
	overlaysEnd = NULL;
}

Container::~Container() {
	clear();
}
}
