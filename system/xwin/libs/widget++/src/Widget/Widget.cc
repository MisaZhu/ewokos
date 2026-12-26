#include <Widget/Widget.h>
#include <Widget/RootWidget.h>
#include <Widget/WidgetWin.h>
#include <x++/X.h>
#include <Widget/Style.h>

namespace Ewok {

struct Widget::Binding {
	Style style{};
	unsigned pointer;
	Binding(): pointer(0) {}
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
	hasPaintClip = false;
	paintClip = {0, 0, 0, 0};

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

void Widget::doTimer(uint32_t fps, uint32_t timerSteps) {
	onTimer(fps, timerSteps);
}

void Widget::setEventFunc(WidgetEventFuncT func, void* arg) {
	onEventFunc = func;
	onEventFuncArg = arg;
}

void Widget::setOnClick(const std::function<void()>& fn) {
	onClickFunc = fn;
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
				if(ev->state == MOUSE_STATE_CLICK && onClickFunc)
					onClickFunc();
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
	grect_t visible = r;
	if(hasPaintClip && !grect_insect(&visible, &paintClip)) {
		dirty = false;
		return;
	}
	if(visible.w <= 0 || visible.h <= 0) {
		dirty = false;
		return;
	}

	RootWidget* root = getRoot();
	if(root != NULL && root->isPartialRepaint() && !root->isDmgFull()) {
		grect_t clip = visible;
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

	graph_set_clip(g, visible.x, visible.y, visible.w, visible.h);
	onRepaint(g, theme, r);
	dirty = false;
}

void Widget::update() {
	dirty = true;
	RootWidget* root = getRoot();
	if(hasStyle() && root != NULL) {
		/* Restore the surface beneath translucent fills and rounded corners. */
		if(root->isPartialRepaint()) {
			root->dirty = true;
			root->addDamage(getRootArea(false));
		}
		else
			root->markFull();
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
	if(binding) binding->pointer = 0;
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

bool Widget::hasStyle() const {
	return binding != NULL && !classes.empty();
}

void Widget::setClass(const char* value) {
	if(value == NULL || *value == 0) {
		if(!binding && classes.empty())
			return;
		classes.clear();
		delete binding;
		binding = NULL;
	}
	else {
		if(binding == NULL)
			binding = new Binding();
		classes = value;
	}
	invalidateStyle();
}

void Widget::addClass(const char* value) {
	if(value == NULL || *value == 0)
		return;
	if(binding == NULL)
		binding = new Binding();
	if(!classes.empty())
		classes += ' ';
	classes += value;
	invalidateStyle();
}

unsigned Widget::computedState() {
	unsigned state = binding != NULL ? binding->pointer : 0;
	if(disabled) state |= Style::Disabled;
	if(styleChecked()) state |= Style::Checked;
	if(styleIndeterminate()) state |= Style::Indeterminate;
	if(styleSelected()) state |= Style::Selected;
	if(styleExpanded()) state |= Style::Expanded;
	if(stylePressed()) state |= Style::Pressed;
	RootWidget* root = getRoot();
	if(root != NULL) {
		if(root->isStyleDark()) state |= Style::Dark;
		Widget* focused = root->getFocused();
		if(focused == this) {
			state |= Style::Focus | Style::FocusVisible;
		}
		for(Widget* p = focused; p != NULL; p = p->father) {
			if(p == this) {
				state |= Style::FocusWithin;
				break;
			}
		}
	}
	return state;
}

const Style* Widget::computedStyle() {
	if(!hasStyle())
		return NULL;
	RootWidget* root = getRoot();
	binding->style = Style::resolve(classes.c_str(), computedState(),
			root ? root->area.w : 0, root ? root->styleTheme() : NULL);
	return &binding->style;
}

Style Widget::resolveStyle(const char* value) {
	RootWidget* root = getRoot();
	return Style::resolve(value, computedState(), root ? root->area.w : 0,
			root ? root->styleTheme() : NULL);
}

void Widget::invalidateStyle() {
	if(hasStyle())
		for(Widget* w = this; w != NULL; w = w->father)
			w->styledTree = true;
	if(father != NULL)
		father->layout();
	if(beContainer)
		static_cast<Container*>(this)->layout();
	dirty = true;
	RootWidget* root = getRoot();
	if(root != NULL)
		root->markFull();
}

void Widget::pointerStyle(xevent_t* ev) {
	if(binding == NULL || disabled)
		return;
	grect_t r = getScreenArea();
	int x = ev->value.mouse.x;
	int y = ev->value.mouse.y;
	unsigned flags = binding->pointer & Style::Active;
	if(ev->state == MOUSE_STATE_UP || ev->state == MOUSE_STATE_CLICK)
		flags = 0;
	if(x >= r.x && x < r.x + r.w && y >= r.y && y < r.y + r.h) {
		flags |= Style::Hover;
		if(ev->state == MOUSE_STATE_DOWN)
			flags |= Style::Active;
	}
	if(flags == binding->pointer)
		return;
	binding->pointer = flags;
	update();
}

static int styleNonnegative(int v) { return v < 0 ? 0 : v; }

static uint32_t styleOp(uint32_t c, int percent) {
	if(percent < 0 || percent >= 100)
		return c;
	return (c & 0xffffffu) | ((((c >> 24) * percent + 50) / 100) << 24);
}

/* Fixed-domain sine approximation: avoid pulling libm into every app. */
static float styleSine(int degrees) {
	int d = degrees % 360;
	if(d < 0) d += 360;
	bool negative = d > 180;
	if(negative) d -= 180;
	float t = d * (180 - d);
	float value = 4 * t / (40500 - t);
	return negative ? -value : value;
}

static float styleTangent(int d) {
	if(d > 80) d = 80;
	if(d < -80) d = -80;
	return styleSine(d) / styleSine(90 - d);
}

static float styleMagnitude(float x) { return x < 0 ? -x : x; }
static float styleLimit(float x, float lo, float hi) { return x < lo ? lo : (x > hi ? hi : x); }

static float styleBoxDistance(float x, float y, float w, float h, float radius) {
	x = styleMagnitude(x) - w + radius;
	y = styleMagnitude(y) - h + radius;
	if(x <= 0 || y <= 0)
		return (x > y ? x : y) - radius;
	float a = x > y ? x : y;
	float b = (x > y ? y : x) / a;
	float n = 1 + b * b;
	float v = (1 + n) * .5f;
	return a * (v + n / v) * .5f - radius;
}

/* Rounded box with shadow, gradient, border and optional rotation/skew. */
static void styleBox(graph_t* g, const grect_t& r, const Style& s, const Style::Frame& f) {
	if(g == NULL || g->buffer == NULL || r.w <= 0 || r.h <= 0 || f.opacity <= 0 || f.scale <= 0)
		return;
	const float scale = styleLimit(f.scale, 1, 1600) * .01f;
	const float sn = styleSine(f.rotate);
	const float cs = styleSine(90 - (f.rotate % 360));
	const float tx = styleTangent(f.skewX);
	const float ty = styleTangent(f.skewY);
	const float det = 1 - tx * ty;
	if(styleMagnitude(det) < .0001f)
		return;
	const float hw = r.w * .5f;
	const float hh = r.h * .5f;
	const float cx = r.x + hw + f.translateX;
	const float cy = r.y + hh + f.translateY;
	const float radius = styleLimit(s.radius, 0, hw < hh ? hw : hh);
	const float blur = styleLimit(s.shadow, 0, 96);
	const float spread = styleLimit(s.shadowSpread, -96, 96);
	bool shadow = s.shadow > 0 || (s.shadow == 0 && (s.shadowX || s.shadowY || s.shadowSpread));
	float pad = shadow && !s.insetShadow ? blur + styleMagnitude(spread) +
			styleMagnitude(s.shadowX) + styleMagnitude(s.shadowY) : 0;
	const float ex = scale * (styleMagnitude(cs - sn * ty) * (hw + pad) +
			styleMagnitude(cs * tx - sn) * (hh + pad)) + 1;
	const float ey = scale * (styleMagnitude(sn + cs * ty) * (hw + pad) +
			styleMagnitude(sn * tx + cs) * (hh + pad)) + 1;
	grect_t clip = {0, 0, g->w, g->h};
	if(g->clip.w > 0 && g->clip.h > 0 && !grect_insect(&g->clip, &clip))
		return;
	int left = (int)styleLimit(cx - ex, clip.x, clip.x + clip.w);
	int top = (int)styleLimit(cy - ey, clip.y, clip.y + clip.h);
	int right = (int)styleLimit(cx + ex, clip.x, clip.x + clip.w);
	int bottom = (int)styleLimit(cy + ey, clip.y, clip.y + clip.h);
	float k = 1 / (scale * det);
	for(int y = top; y < bottom; y++) {
		for(int x = left; x < right; x++) {
			float u = (x + .5f - cx) * cs + (y + .5f - cy) * sn;
			float v = (y + .5f - cy) * cs - (x + .5f - cx) * sn;
			float a = (u - v * tx) * k;
			float b = (v - u * ty) * k;
			float dist = styleBoxDistance(a, b, hw, hh, radius);
			if(dist <= 0) {
				uint32_t color = s.hasGradient() ?
					s.gradientColor((int)(a + hw), (int)(b + hh), r.w, r.h) :
					(s.hasBackground ? s.background : 0);
				if(color >> 24)
					graph_pixel(g, x, y, styleOp(color, f.opacity));
			}
			if(shadow && ((dist <= 0) == s.insetShadow)) {
				float d = styleBoxDistance(a - s.shadowX, b - s.shadowY, hw, hh, radius);
				d = (s.insetShadow ? -d : d) - spread;
				float falloff = blur > 0 ? styleLimit(.5f - d / (2 * blur), 0, 1) : (d <= 0 ? 1 : 0);
				int opacity = (int)(f.opacity * falloff * falloff * (3 - 2 * falloff) + .5f);
				if(opacity)
					graph_pixel(g, x, y, styleOp(s.hasShadowColor ? s.shadowColor : 0x50000000, opacity));
			}
			if(s.borderWidth > 0 && dist <= 0 && dist > -s.borderWidth)
				graph_pixel(g, x, y, styleOp(s.hasBorderColor ? s.borderColor : 0xff000000, f.opacity));
		}
	}
}

void Widget::paintStyle(graph_t* g, XTheme* theme, grect_t r, bool button) {
	if(r.w <= 0 || r.h <= 0)
		return;
	const Style* sp = computedStyle();
	if(sp == NULL)
		return;
	Style s = *sp;
	if(!s.hasBackground && button) {
		s.hasBackground = true;
		s.background = disabled ? theme->basic.bgDisableColor : theme->basic.bgColor;
	}
	if(!s.hasBorderColor)
		s.borderColor = theme->basic.fgColor;
	s.hasBorderColor = true;
	if(!s.hasColor)
		s.color = disabled ? theme->basic.fgDisableColor : theme->basic.fgColor;
	s.hasColor = true;

	Style::Frame frame = s.sample(0, r.w, r.h);
	bool complex = s.hasGradient() || s.shadow > 0 || s.shadowX || s.shadowY ||
		s.shadowSpread || s.rotate || s.scale != 100 || s.translateX ||
		s.translateY || s.skewX || s.skewY;
	if(complex) {
		grect_t old = g->clip;
		grect_t bounds = father != NULL ? father->getRootArea(false) : r;
		if(father != NULL && father->hasPaintClip)
			grect_insect(&bounds, &father->paintClip);
		RootWidget* root = getRoot();
		if(root != NULL && root->isPartialRepaint() && !root->isDmgFull() &&
				!grect_insect(&root->getDamage(), &bounds))
			return;
		graph_set_clip(g, bounds.x, bounds.y, bounds.w, bounds.h);
		styleBox(g, r, s, frame);
		g->clip = old;
		return;
	}
	int radius = styleNonnegative(s.radius);
	int extent = (r.w < r.h ? r.w : r.h) / 2;
	if(radius > extent) radius = extent;
	int opacity = s.opacity < 0 ? 100 : s.opacity;
	if(s.hasBackground) {
		uint32_t bg = styleOp(s.background, opacity);
		if(radius) graph_fill_round(g, r.x, r.y, r.w, r.h, radius, bg);
		else graph_fill_rect(g, r.x, r.y, r.w, r.h, bg);
	}
	if(s.borderWidth > 0 && extent > 0) {
		uint32_t c = styleOp(s.borderColor, opacity);
		int edge = s.borderWidth > extent ? extent : s.borderWidth;
		if(radius) graph_round(g, r.x, r.y, r.w, r.h, radius, edge, c);
		else for(int i = 0; i < edge; ++i)
			graph_rect(g, r.x + i, r.y + i, r.w - 2 * i, r.h - 2 * i, c);
	}
}

void Widget::paintCaption(graph_t* g, XTheme* theme, grect_t r, const char* caption) {
	font_t* font = theme->getFont();
	if(font == NULL)
		return;
	const Style* sp = computedStyle();
	if(sp == NULL)
		return;
	const Style& s = *sp;
	Style::Frame f = s.sample(0, r.w, r.h);
	int w = (int)((int64_t)r.w * f.scale / 100);
	int h = (int)((int64_t)r.h * f.scale / 100);
	r.x += f.translateX + (r.w - w) / 2;
	r.y += f.translateY + (r.h - h) / 2;
	r.w = w;
	r.h = h;
	int edge = styleNonnegative(s.borderWidth);
	int left = styleNonnegative(s.paddingLeft) + edge;
	int top = styleNonnegative(s.paddingTop) + edge;
	r.x += left;
	r.y += top;
	r.w -= left + styleNonnegative(s.paddingRight) + edge;
	r.h -= top + styleNonnegative(s.paddingBottom) + edge;
	if(r.w <= 0 || r.h <= 0)
		return;
	int size = (int)styleLimit((s.fontSize > 0 ? s.fontSize : theme->basic.fontSize) * f.scale / 100, 1, 128);
	int align = FONT_ALIGN_V_CENTER | (s.textAlign == Style::Start ? FONT_ALIGN_LEFT :
		s.textAlign == Style::End ? FONT_ALIGN_RIGHT : FONT_ALIGN_H_CENTER);
	uint32_t color = s.hasColor ? s.color : (disabled ? theme->basic.fgDisableColor : theme->basic.fgColor);
	for(int x = 0; x < (s.bold > 0 ? 2 : 1); x++)
		graph_draw_text_font_align(g, r.x + x, r.y, r.w, r.h, caption, font, size,
				styleOp(color, f.opacity), align);
}

}
