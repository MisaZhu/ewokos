#include <Widget/Widget.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>
#include <x++/X.h>
#ifdef WIDGET_A690
#include <g2dclient/g2dclient.h>
#include <stdlib.h>
#endif

namespace Ewok {

struct Widget::Binding {
	string classes;
	StyleProgram program;
	Style style{};
	StyleElement element{};
	unsigned related=0;
	bool matched=false;
	bool resolved = false;
	unsigned pointer;
	bool painted = false;
	unsigned remaining = 0, duration = 0;
	unsigned elapsed=0;
	Style origin{},current{},target{};
	Style::Frame frame{};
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

static bool moving(const Style&);
void Widget::doTimer(uint32_t fps, uint32_t timerSteps) {
	if(visible && hasStyle() && fps && (binding->remaining || binding->style.animation>0)) {
		Binding& b=*binding;
		unsigned step=(1000+fps-1)/fps;
		b.elapsed+=step;
		b.remaining=b.remaining>step ? b.remaining-step : 0;
		if(getRoot() && (moving(b.style) || moving(b.origin))) getRoot()->markFull();
		else update();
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
	if(hasStyle() && root) {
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
	if(binding) {binding->pointer=0; if(auto root=getRoot()) root->syncStyles();}
	update();
}

void Widget::enable() {
	disabled = false;
	if(binding) if(auto root=getRoot()) root->syncStyles();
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

namespace Ewok {

void Widget::setName(const string& value) {
	name=value;
	if(auto root=getRoot()) if(root->styleSheet().count) root->syncStyles();
}

void RootWidget::setStyleSheet(const StyleSheet& s) {
	sheet=s.rules?s:StyleSheet{};
	syncStyles();
	relayoutStyles();
	markFull();
}

void RootWidget::syncStyles() {
	if(syncing) return;
	syncing=true;
	linkStyle(this,1,1,0);
	syncing=false;
}

void Widget::linkStyle(RootWidget* root,unsigned index,unsigned count,unsigned related) {
	if(root->styleSheet().count && !binding) binding=new Binding;
	unsigned flags=related;
	if(index==1) flags|=Style::First;
	if(index==count) flags|=Style::Last;
	if(count==1) flags|=Style::Only;
	flags|=(index%2?Style::Odd:Style::Even);
	if(binding) {
		Binding& b=*binding;
		b.related=flags;
		auto& e=b.element;
		e.type=styleType();
		e.classes=b.classes.c_str();
		e.id=name.c_str();
		e.data=this;
		e.state=flags | b.pointer;
		if(disabled) e.state|=Style::Disabled;
		if(root->getFocused()==this) e.state|=Style::Focus;
		if(root->isStyleDark()) e.state|=Style::Dark;
		if(styleChecked()) e.state|=Style::Checked;
		e.index=index;
		e.count=count;
		e.parent=father && father->binding ? &father->binding->element : NULL;
		e.previous=prev && prev->binding ? &prev->binding->element : NULL;
		e.attribute=[](const StyleElement* item,const char* attr)->const char* {
			Widget* w=static_cast<Widget*>(item->data);
			if(!strcmp(attr,"name")) return w->getName().c_str();
			if(!strcmp(attr,"disabled") && w->disabled) return "true";
			if(!strcmp(attr,"checked") && w->styleChecked()) return "true";
			return NULL;
		};
		bool matched=false;
		auto& sheet=root->styleSheet();
		if(!*e.classes && !b.program.ops)
			for(unsigned i=0;i<sheet.count;i++)
				if(StyleSheet::matches(sheet.rules[i].selector,e)) {matched=true;break;}
		bool changed=matched!=b.matched;
		b.matched=matched;
		if(!sheet.count && !*e.classes && !b.program.ops) {
			delete binding;
			binding=NULL;
		}
		else if(hasStyle()) {
			if(changed) b.resolved=false;
			invalidateStyle();
			computedStyle();
			if(b.style.group) {
				if(e.state&Style::Hover) related|=Style::GroupHover;
				if(e.state&Style::Active) related|=Style::GroupActive;
				if(e.state&Style::Focus) related|=Style::GroupFocus;
			}
		}
		if(changed) { if(father) father->layout(); root->markFull(); }
	}
	if(!beContainer) return;
	Container* c=static_cast<Container*>(this);
	unsigned n=0;
	related&=Style::GroupHover|Style::GroupActive|Style::GroupFocus;
	styledTree=hasStyle() || root->styleSheet().count;
	for(Widget* w=c->children;w;w=w->next) {
		w->linkStyle(root,++n,c->num,related);
		if(w->styledTree) styledTree=true;
		if(w->hasStyle() && w->binding->style.peer) {
			unsigned st=w->binding->element.state;
			if(st&Style::Hover) related|=Style::PeerHover;
			if(st&Style::Active) related|=Style::PeerActive;
			if(st&Style::Disabled) related|=Style::PeerDisabled;
			if(st&Style::Focus) related|=Style::PeerFocus;
			if(st&Style::Checked) related|=Style::PeerChecked;
		}
	}
}

bool Widget::hasStyle() const {
	return binding && (binding->matched || binding->program.ops || !binding->classes.empty());
}

void Widget::setClass(const char* classes) {
	if(!classes || !*classes) {
		if(!binding) return;
		if(getRoot() && getRoot()->styleSheet().count) {
			binding->classes="";
			binding->program={NULL,0};
			binding->element.classes=binding->classes.c_str();
			getRoot()->syncStyles();
			return;
		}
		delete binding;
		binding = NULL;
	}
	else {
		if(!binding) binding = new Binding();
		binding->program = {NULL,0};
		binding->classes = classes;
	}
	invalidateStyle();
	if(auto root=getRoot()) root->syncStyles();
}

void Widget::setStyle(const StyleProgram& program) {
	if(!program.ops || !program.count) { setClass(NULL); return; }
	if(!binding) binding = new Binding();
	binding->program = program;
	binding->classes = "";
	invalidateStyle();
	if(auto root=getRoot()) root->syncStyles();
}

const Style* Widget::computedStyle() {
	if(!hasStyle()) return NULL;
	RootWidget* root = getRoot();
	unsigned flags = binding->pointer | binding->related;
	if(styleChecked()) flags|=Style::Checked;
	if(disabled) flags |= Style::Disabled;
	if(root && root->isStyleDark()) flags |= Style::Dark;
	if(root && root->getFocused() == this) flags |= Style::Focus;
	int viewport = root ? root->area.w : 0;
	const StyleTheme* palette = root ? root->styleTheme() : NULL;
	binding->resolved = true;
	binding->element.state=flags;
	binding->element.classes=binding->classes.c_str();
	binding->style = binding->program.ops ?
		Style::resolve(binding->program,flags,viewport,palette) :
		root && root->styleSheet().count && binding->element.type ?
		root->styleSheet().resolve(binding->element,viewport,palette) :
		Style::resolve(binding->classes.c_str(),flags,viewport,palette);
	return &binding->style;
}

static bool samePaint(const Style& a,const Style& b) {
	return a.background==b.background && a.color==b.color && a.borderColor==b.borderColor &&
		a.hasBackground==b.hasBackground && a.hasColor==b.hasColor && a.hasBorderColor==b.hasBorderColor &&
		a.fontSize==b.fontSize && a.bold==b.bold && a.textAlign==b.textAlign &&
		a.radius==b.radius && a.borderWidth==b.borderWidth && a.opacity==b.opacity &&
		a.shadow==b.shadow && a.gradient==b.gradient && a.stop==b.stop &&
		a.hasFrom==b.hasFrom && a.from==b.from && a.hasTo==b.hasTo &&
		a.to==b.to && a.hasVia==b.hasVia && a.via==b.via &&
		a.duration==b.duration && a.shadowX==b.shadowX && a.shadowY==b.shadowY &&
		a.shadowSpread==b.shadowSpread && a.shadowColor==b.shadowColor && a.hasShadowColor==b.hasShadowColor &&
		a.insetShadow==b.insetShadow && a.animation==b.animation && a.rotate==b.rotate &&
		a.scale==b.scale && a.translateX==b.translateX && a.translateY==b.translateY &&
		a.skewX==b.skewX && a.skewY==b.skewY;
}

void Widget::invalidateStyle() {
	if(hasStyle() && binding->resolved) {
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
			if(samePaint(a,b)) return;
			if((moving(a)||moving(b)) && getRoot()) {getRoot()->markFull();return;}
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
}

static int nonnegative(int v) { return v < 0 ? 0 : v; }

static uint32_t withOpacity(uint32_t c, int percent) {
	if(percent < 0 || percent >= 100) return c;
	return (c & 0xffffffu) | ((((c>>24)*percent+50)/100)<<24);
}

// Fixed-domain approximation avoids pulling libm into every Widget++ application.
static float sine(int degrees) {
	int d=degrees%360;
	if(d<0) d+=360;
	bool negative=d>180;
	if(negative) d-=180;
	float t=d*(180-d);
	float value=4*t/(40500-t);
	return negative ? -value : value;
}
static float tangent(int d) {
	if(d>80) d=80;
	if(d< -80) d= -80;
	return sine(d)/sine(90-d);
}
static float magnitude(float x) { return x<0 ? -x : x; }
static float limit(float x,float lo,float hi) { return x<lo?lo:(x>hi?hi:x); }
static float boxDistance(float x,float y,float w,float h,float radius) {
	x=magnitude(x)-w+radius;
	y=magnitude(y)-h+radius;
	if(x<=0 || y<=0) return (x>y?x:y)-radius;
	// Only corners require a length. Normalize before Newton iteration.
	float a=x>y?x:y, b=(x>y?y:x)/a;
	float n=1+b*b, v=(1+n)*.5f;
	return a*(v+n/v)*.5f-radius;
}

#include "StyleGPU.inc"

// Sample the original rounded box in local coordinates. Shadow and border
// therefore follow the same transformed edge as the gradient and solid fill.
void styleBox(graph_t* g,const grect_t& r,const Style& s,const Style::Frame& f) {
	if(!g || !g->buffer || r.w<=0 || r.h<=0 || f.opacity<=0 || f.scale<=0) return;
	const float scale=limit(f.scale,1,1600)*.01f;
	const float sn=sine(f.rotate), cs=sine(90-(f.rotate%360));
	const float tx=tangent(f.skewX), ty=tangent(f.skewY);
	const float det=1-tx*ty;
	if(magnitude(det)<.0001f) return;
	const float hw=r.w*.5f, hh=r.h*.5f;
	const float cx=r.x+hw+f.translateX, cy=r.y+hh+f.translateY;
	const float radius=limit(s.radius,0,hw<hh?hw:hh);
	const float blur=limit(s.shadow,0,96);
	const float spread=limit(s.shadowSpread,-96,96);
	bool shadow=s.shadow>0 || (s.shadow==0 && (s.shadowX || s.shadowY || s.shadowSpread));
	float pad=shadow&&!s.insetShadow ? blur+magnitude(spread)+magnitude(s.shadowX)+magnitude(s.shadowY) : 0;
	const float ex=scale*(magnitude(cs-sn*ty)*(hw+pad)+magnitude(cs*tx-sn)*(hh+pad))+1;
	const float ey=scale*(magnitude(sn+cs*ty)*(hw+pad)+magnitude(sn*tx+cs)*(hh+pad))+1;
	grect_t clip={0,0,g->w,g->h};
	if(g->clip.w>0 && g->clip.h>0 && !grect_insect(&g->clip,&clip)) return;
	int left=(int)limit(cx-ex,clip.x,clip.x+clip.w), top=(int)limit(cy-ey,clip.y,clip.y+clip.h);
	int right=(int)limit(cx+ex,clip.x,clip.x+clip.w), bottom=(int)limit(cy+ey,clip.y,clip.y+clip.h);
	float k=1/(scale*det);
#ifdef WIDGET_A690
	if(styleGpu(g,r,s,f,{left,top,right-left,bottom-top},cx,cy,cs,sn,tx,ty,k,
			radius,blur,spread,shadow,false)) return;
#endif
	for(int y=top;y<bottom;y++) for(int x=left;x<right;x++) {
		float u=(x+.5f-cx)*cs+(y+.5f-cy)*sn, v=(y+.5f-cy)*cs-(x+.5f-cx)*sn;
		float a=(u-v*tx)*k, b=(v-u*ty)*k;
		float dist=boxDistance(a,b,hw,hh,radius);
		if(dist<=0) {
			uint32_t color=s.hasGradient()?s.gradientColor((int)(a+hw),(int)(b+hh),r.w,r.h):
				(s.hasBackground?s.background:0);
			if(color>>24) graph_pixel(g,x,y,withOpacity(color,f.opacity));
		}
		if(shadow && ((dist<=0)==s.insetShadow)) {
			float d=boxDistance(a-s.shadowX,b-s.shadowY,hw,hh,radius);
			d=(s.insetShadow?-d:d)-spread;
			float falloff=blur>0 ? limit(.5f-d/(2*blur),0,1) : (d<=0?1:0);
			int opacity=(int)(f.opacity*falloff*falloff*(3-2*falloff)+.5f);
			if(opacity) graph_pixel(g,x,y,withOpacity(s.hasShadowColor?s.shadowColor:0x50000000,opacity));
		}
		if(s.borderWidth>0 && dist<=0 && dist> -s.borderWidth)
			graph_pixel(g,x,y,withOpacity(s.hasBorderColor?s.borderColor:0xff000000,f.opacity));
	}
}

void styleGradient(graph_t* g, const grect_t& r, int radius, const Style& s) {
	if(!g || !g->buffer || !s.hasGradient() || r.w<=0 || r.h<=0) return;
	grect_t clip=r;
	if(!graph_insect(g,&clip)) return;
	if(g->clip.w && g->clip.h && !grect_insect(&g->clip,&clip)) return;
	if(radius>r.w/2) radius=r.w/2;
	if(radius>r.h/2) radius=r.h/2;
	if(radius<0) radius=0;
#ifdef WIDGET_A690
	if(styleGpu(g,r,s,{0,100,0,0,s.opacity,0,0},clip,r.x+r.w*.5f,r.y+r.h*.5f,
			1,0,0,0,1,radius,0,0,false,true)) return;
#endif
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

static bool moving(const Style& s) {
	return s.animation>0 || s.rotate || s.translateX || s.translateY ||
		s.skewX || s.skewY || s.scale!=100 || s.shadow>0 || s.shadowX || s.shadowY || s.shadowSpread;
}
static void tween(Style& s,const Style& a,unsigned elapsed,unsigned duration) {
	if(elapsed>=duration) return;
	auto lerp=[&](int x,int y){return x+(int)((int64_t)(y-x)*elapsed/duration);};
	if(a.hasBackground && s.hasBackground) s.background=Style::mix(a.background,s.background,elapsed,duration);
	if(a.hasColor && s.hasColor) s.color=Style::mix(a.color,s.color,elapsed,duration);
	if(a.hasBorderColor && s.hasBorderColor) s.borderColor=Style::mix(a.borderColor,s.borderColor,elapsed,duration);
	s.rotate=lerp(a.rotate,s.rotate);
	s.scale=lerp(a.scale,s.scale);
	s.opacity=lerp(a.opacity<0?100:a.opacity,s.opacity<0?100:s.opacity);
	s.translateX=lerp(a.translateX,s.translateX);
	s.translateY=lerp(a.translateY,s.translateY);
	s.skewX=lerp(a.skewX,s.skewX);
	s.skewY=lerp(a.skewY,s.skewY);
}

void Widget::paintStyle(graph_t* g, XTheme* theme, grect_t r, bool button) {
	if(r.w<=0 || r.h<=0) return;
	Style s=*computedStyle();
	if(!s.hasBackground && button) {
		s.hasBackground=true;
		s.background=disabled?theme->basic.bgDisableColor:theme->basic.bgColor;
	}
	if(!s.hasBorderColor) s.borderColor=theme->basic.fgColor;
	s.hasBorderColor=true;
	if(!s.hasColor) s.color=disabled?theme->basic.fgDisableColor:theme->basic.fgColor;
	s.hasColor=true;
	Binding& b=*binding;
	if(!b.painted || !samePaint(s,b.target)) {
		if(b.target.animation!=s.animation) b.elapsed=0;
		b.origin=b.current;
		b.remaining=b.duration=b.painted && s.duration>0 ? s.duration : 0;
		b.target=s;
		b.painted=true;
	}
	tween(s,b.origin,b.duration-b.remaining,b.duration);
	b.current=s;
	b.frame=s.sample(b.elapsed,r.w,r.h);
	if(moving(s)) {
		// Repaint against the containing surface. The animated footprint can
		// extend past the original layout allocation, particularly for ping.
		grect_t old=g->clip;
		grect_t bounds=father?father->getRootArea(false):r;
		auto root=getRoot();
		if(root && root->isPartialRepaint() && !root->isDmgFull() &&
			!grect_insect(&root->getDamage(),&bounds)) return;
		graph_set_clip(g,bounds.x,bounds.y,bounds.w,bounds.h);
		styleBox(g,r,s,b.frame);
		g->clip=old;
		return;
	}
	int radius=nonnegative(s.radius);
	int extent=(r.w<r.h?r.w:r.h)/2;
	if(radius>extent) radius=extent;
	if(s.hasGradient()) styleGradient(g,r,radius,s);
	else if(s.hasBackground) {
		uint32_t bg=withOpacity(s.background,b.frame.opacity);
		if(radius) graph_fill_round(g,r.x,r.y,r.w,r.h,radius,bg);
		else graph_fill_rect(g,r.x,r.y,r.w,r.h,bg);
	}
	if(s.borderWidth>0 && extent>0) {
		uint32_t c=withOpacity(s.borderColor,b.frame.opacity);
		int edge=s.borderWidth>extent ? extent : s.borderWidth;
		if(radius) graph_round(g,r.x,r.y,r.w,r.h,radius,edge,c);
		else for(int i=0;i<edge;++i) graph_rect(g,r.x+i,r.y+i,r.w-2*i,r.h-2*i,c);
	}
}

void Widget::paintCaption(graph_t* g, XTheme* theme, grect_t r, const char* caption) {
	font_t* font = theme->getFont();
	if(!font) return;
	const Style& s = binding->current;
	const auto& f=binding->frame;
	int w=(int)((int64_t)r.w*f.scale/100), h=(int)((int64_t)r.h*f.scale/100);
	r.x+=f.translateX+(r.w-w)/2;
	r.y+=f.translateY+(r.h-h)/2;
	r.w=w; r.h=h;
	int edge = nonnegative(s.borderWidth);
	int left = nonnegative(s.paddingLeft)+edge, top = nonnegative(s.paddingTop)+edge;
	r.x += left;
	r.y += top;
	r.w -= left+nonnegative(s.paddingRight)+edge;
	r.h -= top+nonnegative(s.paddingBottom)+edge;
	if(r.w<=0 || r.h<=0) return;
	int size=(int)limit((s.fontSize>0?s.fontSize:theme->basic.fontSize)*f.scale/100,1,128);
	int align = FONT_ALIGN_V_CENTER | (s.textAlign==Style::Start ? FONT_ALIGN_LEFT :
		s.textAlign==Style::End ? FONT_ALIGN_RIGHT : FONT_ALIGN_H_CENTER);
	uint32_t color = s.hasColor ? s.color : (disabled ? theme->basic.fgDisableColor : theme->basic.fgColor);
	for(int x=0;x<(s.bold>0 ? 2 : 1);x++)
		graph_draw_text_font_align(g,r.x+x,r.y,r.w,r.h,caption,font,size,withOpacity(color,f.opacity),align);
}

}
