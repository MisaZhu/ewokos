#include <Widget/Widget.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>
#include <x++/X.h>

namespace Ewok {

struct Widget::Binding {
	string classes;
	StyleProgram program;
	Style style{};
	bool resolved = false;
	unsigned pointer;
	bool painted = false;
	unsigned remaining = 0, duration = 0;
	uint32_t origin = 0, current = 0, target = 0;
	Binding(): program{NULL, 0}, pointer(0) {}
};

Widget::Widget(void)  { 
	binding = NULL;
	styledTree = false;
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
	disabled = false;
	themePrivate = NULL;
	visible = true;

	onEventFunc = NULL;
	onEventFuncArg = NULL;
}

Widget::~Widget(void)  {
	delete binding;
	if(themePrivate != NULL)
		delete themePrivate;
}

void Widget::setAttr(const string& attr, json_var_t*value) {
	if(attr == "class") {
		setClass(json_var_get_str(value));
	}
	else if(attr == "id") {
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

static uint32_t interpolate(uint32_t from, uint32_t to, unsigned t, unsigned duration);

void Widget::doTimer(uint32_t fps, uint32_t timerSteps) {
	if(binding && binding->remaining && fps) {
		Binding& b = *binding;
		unsigned step = (1000+fps-1)/fps;
		b.remaining = b.remaining>step ? b.remaining-step : 0;
		b.current = interpolate(b.origin,b.target,b.duration-b.remaining,b.duration);
		update();
	}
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
		/* raw-write the theme background the way the legacy clear+root-fill
		 * pair lays it, so ink-only widgets (labels) don't ghost. Widgets
		 * that manage their own canvas (ConsoleWidget) override repaint. */
		if(!binding) graph_set(g, clip.x, clip.y, clip.w, clip.h, theme->basic.bgColor);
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
	if(binding && root) {
		// Rebuild the background under translucent fills and rounded corners.
		if(root->isPartialRepaint()) {
			root->dirty = true;
			root->addDamage(getRootArea(false));
		}
		else root->markFull();
		return;
	}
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

	if(root != NULL)
		root->refresh();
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
	if(binding) {binding->pointer=0; invalidateStyle();}
	update();
}

void Widget::enable() {
	disabled = false;
	if(binding) invalidateStyle();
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
	if(area.w == w && area.h == h)
		return;
	if(w < 0)
		w = 0;
	if(h < 0)
		h = 0;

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

namespace Ewok {

bool Widget::hasStyle() const { return binding != NULL; }

void Widget::setClass(const char* classes) {
	if(!classes || !*classes) {
		if(!binding) return;
		delete binding;
		binding = NULL;
	}
	else {
		if(!binding) binding = new Binding();
		binding->program = {NULL,0};
		binding->classes = classes;
	}
	invalidateStyle();
}

void Widget::setStyle(const StyleProgram& program) {
	if(!program.ops || !program.count) { setClass(NULL); return; }
	if(!binding) binding = new Binding();
	binding->program = program;
	binding->classes = "";
	invalidateStyle();
}

const Style* Widget::computedStyle() {
	if(!binding) return NULL;
	RootWidget* root = getRoot();
	unsigned flags = binding->pointer;
	if(disabled) flags |= Style::Disabled;
	if(root && root->isStyleDark()) flags |= Style::Dark;
	if(root && root->getFocused() == this) flags |= Style::Focus;
	int viewport = root ? root->area.w : 0;
	const StyleTheme* palette = root ? root->styleTheme() : NULL;
	binding->resolved = true;
	binding->style = binding->program.ops ?
		Style::resolve(binding->program,flags,viewport,palette) :
		Style::resolve(binding->classes.c_str(),flags,viewport,palette);
	return &binding->style;
}

void Widget::invalidateStyle() {
	if(binding && binding->resolved) {
		const Style a=binding->style;
		const Style& b=*computedStyle();
		if(a.width==b.width && a.height==b.height &&
			a.minWidth==b.minWidth && a.minHeight==b.minHeight &&
			a.maxWidth==b.maxWidth && a.maxHeight==b.maxHeight &&
			a.paddingLeft==b.paddingLeft && a.paddingRight==b.paddingRight &&
			a.paddingTop==b.paddingTop && a.paddingBottom==b.paddingBottom &&
			a.marginLeft==b.marginLeft && a.marginRight==b.marginRight &&
			a.marginTop==b.marginTop && a.marginBottom==b.marginBottom &&
			a.columns==b.columns && a.gap==b.gap && a.flex==b.flex && a.row==b.row && a.justify==b.justify &&
			a.align==b.align && a.borderWidth==b.borderWidth) {
			// Ancestors also receive pointer tracking. A noninteractive root
			// must not upgrade the child's damage to a full repaint.
			if(a.hasBackground==b.hasBackground && a.background==b.background &&
				a.hasColor==b.hasColor && a.color==b.color &&
				a.hasBorderColor==b.hasBorderColor && a.borderColor==b.borderColor &&
				a.fontSize==b.fontSize && a.bold==b.bold && a.textAlign==b.textAlign &&
				a.radius==b.radius && a.opacity==b.opacity && a.shadow==b.shadow &&
				a.gradient==b.gradient && a.hasFrom==b.hasFrom && a.from==b.from &&
				a.hasVia==b.hasVia && a.via==b.via && a.hasTo==b.hasTo && a.to==b.to &&
				a.duration==b.duration) return;
			update();
			return;
		}
	}
	for(Widget* w=this; w; w=w->father) {
		w->styledTree = w->hasStyle();
		if(!w->styledTree && w->beContainer)
			for(Widget* c=static_cast<Container*>(w)->children;c;c=c->next)
				if(c->styledTree) { w->styledTree=true; break; }
	}
	if(father) father->layout();
	if(beContainer) static_cast<Container*>(this)->layout();
	dirty = true;
	RootWidget* root = getRoot();
	if(root) root->markFull();
}

void Widget::pointerStyle(xevent_t* ev) {
	if(!binding || disabled) return;
	grect_t r = getScreenArea();
	int x = ev->value.mouse.x, y = ev->value.mouse.y;
	unsigned flags = binding->pointer & Style::Active;
	if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK) flags = 0;
	if(x >= r.x && x < r.x+r.w && y >= r.y && y < r.y+r.h) {
		flags |= Style::Hover;
		if(ev->state == MOUSE_STATE_DOWN) flags |= Style::Active;
	}
	if(flags == binding->pointer) return;
	binding->pointer = flags;
	invalidateStyle();
}

static int nonnegative(int v) { return v < 0 ? 0 : v; }

static uint32_t withOpacity(uint32_t c, int percent) {
	if(percent < 0 || percent >= 100) return c;
	return (c & 0xffffffu) | ((((c>>24)*percent+50)/100)<<24);
}

static uint32_t interpolate(uint32_t from, uint32_t to, unsigned t, unsigned duration) {
	uint32_t result = 0;
	for(int shift=0;shift<32;shift+=8) {
		unsigned a=(from>>shift)&255, b=(to>>shift)&255;
		result |= ((a*(duration-t)+b*t)/duration)<<shift;
	}
	return result;
}

void styleGradient(graph_t* g, const grect_t& r, int radius, const Style& s) {
	if(!g || !g->buffer || !s.hasGradient() || r.w<=0 || r.h<=0) return;
	grect_t clip=r;
	if(!graph_insect(g,&clip)) return;
	if(g->clip.w && g->clip.h && !grect_insect(&g->clip,&clip)) return;
	if(radius>r.w/2) radius=r.w/2;
	if(radius>r.h/2) radius=r.h/2;
	if(radius<0) radius=0;
	for(int y=clip.y;y<clip.y+clip.h;y++) {
		int v=y-r.y;
		int dy=v<radius ? radius-v-1 : (v>=r.h-radius ? v-r.h+radius : 0);
		for(int x=clip.x;x<clip.x+clip.w;x++) {
			int u=x-r.x;
			int dx=u<radius ? radius-u-1 : (u>=r.w-radius ? u-r.w+radius : 0);
			if((int64_t)dx*dx+(int64_t)dy*dy>(int64_t)radius*radius) continue;
			graph_pixel(g,x,y,withOpacity(s.gradientColor(u,v,r.w,r.h),s.opacity));
		}
	}
}

void styleGradient(graph_t* g, const grect_t& r, int radius,
		uint32_t from, uint32_t to, int direction) {
	Style s{};
	s.from=from;
	s.to=to;
	s.hasFrom=s.hasTo=true;
	s.gradient=direction;
	s.opacity=100;
	styleGradient(g,r,radius,s);
}

void Widget::paintStyle(graph_t* g, XTheme* theme, grect_t r, bool button) {
	const Style& s = *computedStyle();
	if(r.w <= 0 || r.h <= 0) return;
	int radius = nonnegative(s.radius);
	int extent = (r.w < r.h ? r.w : r.h)/2;
	int shadow = nonnegative(s.shadow);
	if(shadow > extent) shadow = extent;
	if(shadow > 32) shadow = 32;
	if(radius>extent) radius=extent;
	if(shadow) {
		graph_shadow_round(g,r.x,r.y,r.w,r.h,radius,shadow,withOpacity(0x50000000,s.opacity));
		r.w -= shadow;
		r.h -= shadow;
		extent = (r.w < r.h ? r.w : r.h)/2;
	}
	if(radius > extent) radius = extent;
	if(s.hasGradient()) {
		binding->remaining=0;
		binding->painted=false;
		styleGradient(g,r,radius,s);
	}
	else if(s.hasBackground || button) {
		uint32_t bg = s.hasBackground ? s.background :
			(disabled ? theme->basic.bgDisableColor : theme->basic.bgColor);
		uint32_t target = withOpacity(bg,s.opacity);
		Binding& b = *binding;
		if(!b.painted || s.duration <= 0) {
			b.current = b.target = target;
			b.remaining = 0;
		}
		else if(b.target != target) {
			b.origin = b.current;
			b.target = target;
			b.remaining = b.duration = s.duration;
		}
		b.painted = true;
		if(radius) graph_fill_round(g,r.x,r.y,r.w,r.h,radius,b.current);
		else graph_fill_rect(g,r.x,r.y,r.w,r.h,b.current);
	}
	if(s.borderWidth > 0 && extent > 0) {
		uint32_t c = withOpacity(s.hasBorderColor ? s.borderColor : theme->basic.fgColor,s.opacity);
		int edge = s.borderWidth > extent ? extent : s.borderWidth;
		if(radius) graph_round(g,r.x,r.y,r.w,r.h,radius,edge,c);
		else for(int i=0;i<edge;++i) graph_rect(g,r.x+i,r.y+i,r.w-2*i,r.h-2*i,c);
	}
}

void Widget::paintCaption(graph_t* g, XTheme* theme, grect_t r, const char* caption) {
	font_t* font = theme->getFont();
	if(!font) return;
	const Style& s = binding->style;
	int edge = nonnegative(s.borderWidth);
	int left = nonnegative(s.paddingLeft)+edge, top = nonnegative(s.paddingTop)+edge;
	r.x += left;
	r.y += top;
	r.w -= left+nonnegative(s.paddingRight)+edge+nonnegative(s.shadow);
	r.h -= top+nonnegative(s.paddingBottom)+edge+nonnegative(s.shadow);
	if(r.w<=0 || r.h<=0) return;
	int size = s.fontSize>0 ? s.fontSize : theme->basic.fontSize;
	int align = FONT_ALIGN_V_CENTER | (s.textAlign==Style::Start ? FONT_ALIGN_LEFT :
		s.textAlign==Style::End ? FONT_ALIGN_RIGHT : FONT_ALIGN_H_CENTER);
	uint32_t color = s.hasColor ? s.color : (disabled ? theme->basic.fgDisableColor : theme->basic.fgColor);
	for(int x=0;x<(s.bold>0 ? 2 : 1);x++)
		graph_draw_text_font_align(g,r.x+x,r.y,r.w,r.h,caption,font,size,withOpacity(color,s.opacity),align);
}

}
