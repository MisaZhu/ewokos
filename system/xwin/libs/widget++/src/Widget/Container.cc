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
	bool useStyles = hasStyle();
	if(styledTree && !useStyles)
		for(Widget* child = children; child != NULL; child = child->next)
			if(child->hasStyle() || child->styledTree) {
				useStyles = true;
				break;
			}
	if(useStyles && (type == VERTICAL || type == HORIZONTAL)) {
		if(arranging)
			return;
		arranging = true;
		layoutStyled();
		arranging = false;
	}
	else if(type == VERTICAL)
		layoutV();
	else if(type == HORIZONTAL)
		layoutH();
	else if(type == OVERLAP)
		layoutO();
	onLayout();
}

void  Container::onResize() { 
	if(beRoot && styledTree)
		relayoutStyles();
	else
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
	if(child->hasStyle() || child->styledTree)
		for(Widget* p = this; p != NULL; p = p->father)
			p->styledTree = true;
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
	if(styledTree) {
		RootWidget* root = getRoot();
		if(root != NULL)
			root->markFull();
	}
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
		const grect_t& r, const grect_t& clip, bool partial,
		const grect_t& bounds) {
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
		   propagation) or manage their own canvas (ConsoleWidget). */
		if(!dirty && !wd->isAlpha() && wd->isDirty() && wd->isVisible()) {
			grect_t wa = wd->getRootArea(false);
			graph_set_clip(g, wa.x, wa.y, wa.w, wa.h);
			onRepaint(g, theme, r);
		}
		if(clipChildren || hasPaintClip) {
			wd->hasPaintClip = true;
			wd->paintClip = bounds;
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
	grect_t bounds = r;
	if(hasPaintClip && (!grect_insect(&bounds, &paintClip) ||
			bounds.w <= 0 || bounds.h <= 0))
		return;
	grect_t clip = bounds;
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
		repaintChild(g, theme, wd, r, clip, partial, bounds);
		wd = wd->next;
	}
	/* overlays paint above every regular child, in add order */
	wd = overlays;
	while(wd != NULL) {
		repaintChild(g, theme, wd, r, clip, partial, bounds);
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
	arranging = false;
	clipChildren = false;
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
void Container::pointerStyles(xevent_t* ev) {
	if(!visible || !styledTree)
		return;
	pointerStyle(ev);
	for(Widget* w = children; w != NULL; w = w->next) {
		if(w->beContainer)
			static_cast<Container*>(w)->pointerStyles(ev);
		else if(w->binding != NULL)
			w->pointerStyle(ev);
	}
	for(Widget* w = overlays; w != NULL; w = w->next) {
		if(w->beContainer)
			static_cast<Container*>(w)->pointerStyles(ev);
		else if(w->binding != NULL)
			w->pointerStyle(ev);
	}
}

void Container::relayoutStyles() {
	if(!styledTree)
		return;
	layout();
	for(Widget* w = children; w != NULL; w = w->next)
		if(w->beContainer)
			static_cast<Container*>(w)->relayoutStyles();
}

static int stylePositive(int n) { return n < 0 ? 0 : n; }

static int styleBound(int n, int min, int max) {
	if(max >= 0 && n > max)
		n = max;
	return stylePositive(n < min ? min : n);
}

/* Flexbox-like layout driven by resolved Tailwind styles. Fixed dimensions and
 * outer margins consume space first; remaining length is shared among flexible
 * children using flex weights. Without any styles this is never reached. */
void Container::layoutStyled() {
	const Style* p = computedStyle();
	bool row = p != NULL && p->row >= 0 ? p->row != 0 : type == HORIZONTAL;
	int edge = p != NULL ? stylePositive(p->borderWidth) : 0;
	int left = edge + (p != NULL ? stylePositive(p->paddingLeft) : 0);
	int top = edge + (p != NULL ? stylePositive(p->paddingTop) : 0);
	int w = stylePositive(area.w - left - edge - (p != NULL ? stylePositive(p->paddingRight) : 0));
	int h = stylePositive(area.h - top - edge - (p != NULL ? stylePositive(p->paddingBottom) : 0));
	int gap = p != NULL ? stylePositive(p->gap) : 0;
	int align = p != NULL ? p->align : -1;
	int justify = p != NULL ? p->justify : -1;

	if(p != NULL && p->columns > 0 && num > 0) {
		int count = 0;
		for(Widget* child = children; child != NULL; child = child->next)
			if(child->visible)
				++count;
		if(!count)
			return;
		int cols = p->columns;
		int rows = (count - 1) / cols + 1;
		int cw = stylePositive(w - (cols - 1) * gap);
		int ch = stylePositive(h - (rows - 1) * gap);
		int i = 0;
		for(Widget* child = children; child != NULL; child = child->next) {
			if(!child->visible)
				continue;
			int col = i % cols;
			int line = i / cols;
			int x = cw * col / cols;
			int y = ch * line / rows;
			int width = cw * (col + 1) / cols - x;
			int height = ch * (line + 1) / rows - y;
			x += left + col * gap;
			y += top + line * gap;
			const Style* s = child->computedStyle();
			if(s != NULL) {
				x += stylePositive(s->marginLeft);
				y += stylePositive(s->marginTop);
				width -= stylePositive(s->marginLeft) + stylePositive(s->marginRight);
				height -= stylePositive(s->marginTop) + stylePositive(s->marginBottom);
				width = styleBound(s->width >= 0 ? s->width : width, s->minWidth, s->maxWidth);
				height = styleBound(s->height >= 0 ? s->height : height, s->minHeight, s->maxHeight);
			}
			child->setArea(x, y, width, height);
			++i;
		}
		return;
	}

	int length = row ? w : h;
	int breadth = row ? h : w;
	int count = 0;
	int flex = 0;
	int available = length;
	for(int pass = 0; pass <= 1; pass++) {
		int pos = row ? left : top;
		if(pass && !flex && available > 0) {
			if(justify == Style::Center)
				pos += available / 2;
			else if(justify == Style::End)
				pos += available;
			else if(justify == Style::Between && count > 1)
				gap += available / (count - 1);
			else if(justify == Style::Evenly && count) {
				pos += available / (count + 1);
				gap += available / (count + 1);
			}
			else if(justify == Style::Around && count) {
				pos += available / count / 2;
				gap += available / count;
			}
		}
		for(Widget* child = children; child != NULL; child = child->next) {
			if(!child->visible)
				continue;
			const Style* s = child->computedStyle();
			int before = 0, after = 0, start = 0, end = 0, main = -1, cross = -1;
			if(s != NULL) {
				before = stylePositive(row ? s->marginLeft : s->marginTop);
				after = stylePositive(row ? s->marginRight : s->marginBottom);
				start = stylePositive(row ? s->marginTop : s->marginLeft);
				end = stylePositive(row ? s->marginBottom : s->marginRight);
				main = row ? s->width : s->height;
				cross = row ? s->height : s->width;
			}
			if(main == -2)
				main = stylePositive(length - before - after);
			if(main < 0 && child->fixed)
				main = row ? child->area.w : child->area.h;
			if(main >= 0 && s != NULL)
				main = styleBound(main, row ? s->minWidth : s->minHeight,
						row ? s->maxWidth : s->maxHeight);
			int weight = s != NULL && s->flex > 0 ? s->flex : 1;
			if(!pass) {
				if(count++)
					available -= gap;
				available -= before + after;
				if(main < 0)
					flex += weight;
				else
					available -= main;
				continue;
			}
			if(main < 0) {
				main = flex ? (int)((int64_t)stylePositive(available) * weight / flex) : 0;
				if(s != NULL)
					main = styleBound(main, row ? s->minWidth : s->minHeight,
							row ? s->maxWidth : s->maxHeight);
				flex -= weight;
				available -= main;
			}
			int room = stylePositive(breadth - start - end);
			if(cross < 0)
				cross = room;
			if(s != NULL)
				cross = styleBound(cross, row ? s->minHeight : s->minWidth,
						row ? s->maxHeight : s->maxWidth);
			int offset = (row ? top : left) + start;
			if(align == Style::Center)
				offset += (room - cross) / 2;
			if(align == Style::End)
				offset += room - cross;
			pos += before;
			if(row)
				child->setArea(pos, offset, main, cross);
			else
				child->setArea(offset, pos, cross, main);
			pos += main + after + gap;
		}
	}
}

}
