#ifndef WIDGET_EWUI_HH
#define WIDGET_EWUI_HH

/*
 * EWUI-style declarative builders for Widget++, backed by Tailwind utilities.
 *
 * The API mirrors EWUI's element chains:
 *
 *   Element root = rootEl().flex().flex_col().p_6().gap_4()
 *       .bg("slate-900").text_color("slate-100")
 *       .child(label("Hello").text_2xl().font_bold())
 *       .child(button("Click").px_4().py_2().rounded_lg().bg("blue-500")
 *              .hover([](Tw& s) { s.bg("blue-600"); })
 *              .on_click([&] { ... }));
 *
 * Style methods append Tailwind utility classes to the underlying Widget.
 * hover/active/focus/disabled/dark/responsive closures append the matching
 * variant, so the same Style parser resolves the final state per frame.
 */

#include <Widget/Style.h>
#include <Widget/Widget.h>
#include <Widget/Container.h>
#include <Widget/Blank.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/EditLine.h>
#include <Widget/RootWidget.h>
#include <Widget/Checkbox.h>
#include <Widget/Radio.h>
#include <Widget/Toggle.h>
#include <Widget/Progress.h>
#include <Widget/Collapsible.h>
#include <Widget/Accordion.h>
#include <Widget/Tabs.h>
#include <Widget/Avatar.h>
#include <Widget/Link.h>
#include <Widget/NumberInput.h>
#include <Widget/OtpInput.h>
#include <Widget/Pagination.h>
#include <Widget/Toolbar.h>
#include <Widget/TitleBar.h>
#include <Widget/Toast.h>
#include <Widget/Canvas.h>
#include <Widget/Markdown.h>

#include <functional>
#include <memory>
#include <stdio.h>
#include <string>
#include <utility>

namespace Ewok {

/* EWUI-like color helpers. rgb() takes 0xRRGGBB and adds opaque alpha;
 * rgba() takes 0xRRGGBBAA. Both emit Tailwind bracket colors. */
struct Color {
	uint32_t rgba;
};

inline Color rgb(uint32_t value) {
	return Color{((value & 0xffffffu) << 8) | 0xffu};
}

inline Color rgba(uint32_t value) {
	return Color{value};
}

class StyleWriter;

template <typename Derived>
class StyleOps {
protected:
	Derived& self() { return *static_cast<Derived*>(this); }

	Derived& add(const char* token) {
		static_cast<Derived*>(this)->writeToken(token);
		return self();
	}

	Derived& addPrefixed(const char* prefix, const char* value) {
		std::string token(prefix);
		token += value;
		return add(token.c_str());
	}

	Derived& addColor(const char* prefix, Color color) {
		char buf[40];
		snprintf(buf, sizeof(buf), "[#%08x]", (unsigned)color.rgba);
		return addPrefixed(prefix, buf);
	}

	template <typename F>
	Derived& variant(const char* name, F fn) {
		typename Derived::Prefix writer(
				static_cast<Derived*>(this)->targetWidget(),
				static_cast<Derived*>(this)->prefix() + name);
		fn(writer);
		return self();
	}

public:
	/* Raw Tailwind utilities, e.g. raw_class("p-4 bg-slate-900"). */
	Derived& raw_class(const char* classes) { return add(classes); }

	/* Layout */
	Derived& flex() { return add("flex-row"); }
	Derived& flex_row() { return add("flex-row"); }
	Derived& flex_col() { return add("flex-col"); }
	Derived& flex_wrap() { return add("flex-wrap"); }
	Derived& flex_nowrap() { return add("flex-nowrap"); }
	Derived& flex_1() { return add("flex-1"); }
	Derived& flex_none() { return add("flex-none"); }
	Derived& grid() { return add("grid"); }
	Derived& grid_cols(int columns) {
		char buf[32];
		snprintf(buf, sizeof(buf), "grid-cols-%d", columns);
		return add(buf);
	}
	Derived& items_start() { return add("items-start"); }
	Derived& items_center() { return add("items-center"); }
	Derived& items_end() { return add("items-end"); }
	Derived& items_stretch() { return add("items-stretch"); }
	Derived& justify_start() { return add("justify-start"); }
	Derived& justify_center() { return add("justify-center"); }
	Derived& justify_end() { return add("justify-end"); }
	Derived& justify_between() { return add("justify-between"); }
	Derived& justify_around() { return add("justify-around"); }
	Derived& justify_evenly() { return add("justify-evenly"); }
	Derived& absolute() { return add("absolute"); }
	Derived& relative() { return add("relative"); }
	Derived& overflow_hidden() { return add("overflow-hidden"); }
	Derived& overflow_visible() { return add("overflow-visible"); }

	/* Colors */
	Derived& bg(const char* color) { return addPrefixed("bg-", color); }
	Derived& bg(Color color) { return addColor("bg-", color); }
	Derived& text_color(const char* color) { return addPrefixed("text-", color); }
	Derived& text_color(Color color) { return addColor("text-", color); }
	Derived& border_color(const char* color) { return addPrefixed("border-", color); }
	Derived& border_color(Color color) { return addColor("border-", color); }
	Derived& from(const char* color) { return addPrefixed("from-", color); }
	Derived& from(Color color) { return addColor("from-", color); }
	Derived& via(const char* color) { return addPrefixed("via-", color); }
	Derived& via(Color color) { return addColor("via-", color); }
	Derived& to(const char* color) { return addPrefixed("to-", color); }
	Derived& to(Color color) { return addColor("to-", color); }
	Derived& shadow_color(const char* color) { return addPrefixed("shadow-", color); }
	Derived& shadow_color(Color color) { return addColor("shadow-", color); }

	/* Typography */
	Derived& text_left() { return add("text-left"); }
	Derived& text_center() { return add("text-center"); }
	Derived& text_right() { return add("text-right"); }
	Derived& text_xs() { return add("text-xs"); }
	Derived& text_sm() { return add("text-sm"); }
	Derived& text_base() { return add("text-base"); }
	Derived& text_lg() { return add("text-lg"); }
	Derived& text_xl() { return add("text-xl"); }
	Derived& text_2xl() { return add("text-2xl"); }
	Derived& text_3xl() { return add("text-3xl"); }
	Derived& text_4xl() { return add("text-4xl"); }
	Derived& text_5xl() { return add("text-5xl"); }
	Derived& text_6xl() { return add("text-6xl"); }
	Derived& font_normal() { return add("font-normal"); }
	Derived& font_medium() { return add("font-medium"); }
	Derived& font_semibold() { return add("font-semibold"); }
	Derived& font_bold() { return add("font-bold"); }
	Derived& font_extrabold() { return add("font-extrabold"); }

	/* Borders, radius, shadows, effects */
	Derived& border() { return add("border"); }
	Derived& border_0() { return add("border-0"); }
	Derived& border_1() { return add("border-1"); }
	Derived& border_2() { return add("border-2"); }
	Derived& border_4() { return add("border-4"); }
	Derived& border_8() { return add("border-8"); }
	Derived& rounded_none() { return add("rounded-none"); }
	Derived& rounded_sm() { return add("rounded-sm"); }
	Derived& rounded() { return add("rounded"); }
	Derived& rounded_md() { return add("rounded-md"); }
	Derived& rounded_lg() { return add("rounded-lg"); }
	Derived& rounded_xl() { return add("rounded-xl"); }
	Derived& rounded_2xl() { return add("rounded-2xl"); }
	Derived& rounded_3xl() { return add("rounded-3xl"); }
	Derived& rounded_full() { return add("rounded-full"); }
	Derived& shadow_none() { return add("shadow-none"); }
	Derived& shadow_sm() { return add("shadow-sm"); }
	Derived& shadow() { return add("shadow"); }
	Derived& shadow_md() { return add("shadow-md"); }
	Derived& shadow_lg() { return add("shadow-lg"); }
	Derived& shadow_xl() { return add("shadow-xl"); }
	Derived& shadow_2xl() { return add("shadow-2xl"); }
	Derived& opacity(int percent) {
		char buf[32];
		snprintf(buf, sizeof(buf), "opacity-%d", percent);
		return add(buf);
	}

	/* Gradients */
	Derived& bg_gradient_to_r() { return add("bg-gradient-to-r"); }
	Derived& bg_gradient_to_l() { return add("bg-gradient-to-l"); }
	Derived& bg_gradient_to_t() { return add("bg-gradient-to-t"); }
	Derived& bg_gradient_to_b() { return add("bg-gradient-to-b"); }
	Derived& bg_gradient_to_br() { return add("bg-gradient-to-br"); }
	Derived& bg_gradient_to_bl() { return add("bg-gradient-to-bl"); }
	Derived& bg_gradient_to_tr() { return add("bg-gradient-to-tr"); }
	Derived& bg_gradient_to_tl() { return add("bg-gradient-to-tl"); }
	Derived& bg_linear_45() { return add("bg-linear-45"); }
	Derived& bg_radial() { return add("bg-radial"); }
	Derived& bg_conic() { return add("bg-conic"); }
	Derived& to_70() { return add("to-70%"); }

	/* Sizing and spacing scale: p_4 -> p-4, gap_2 -> gap-2, w_full -> w-full */
	Derived& w_full() { return add("w-full"); }
	Derived& h_full() { return add("h-full"); }
	Derived& size_full() { return add("w-full").add("h-full"); }

#define EWOK_TW_SCALE_ONE(NAME, TOKEN, N) \
	Derived& NAME##_##N() { return add(TOKEN #N); }
#define EWOK_TW_SCALE_LIST(NAME, TOKEN) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 0) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 1) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 2) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 3) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 4) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 5) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 6) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 7) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 8) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 9) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 10) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 11) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 12) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 16) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 20) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 24) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 32) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 40) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 48) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 56) \
	EWOK_TW_SCALE_ONE(NAME, TOKEN, 64)

	EWOK_TW_SCALE_LIST(p, "p-")
	EWOK_TW_SCALE_LIST(px, "px-")
	EWOK_TW_SCALE_LIST(py, "py-")
	EWOK_TW_SCALE_LIST(pt, "pt-")
	EWOK_TW_SCALE_LIST(pr, "pr-")
	EWOK_TW_SCALE_LIST(pb, "pb-")
	EWOK_TW_SCALE_LIST(pl, "pl-")
	EWOK_TW_SCALE_LIST(m, "m-")
	EWOK_TW_SCALE_LIST(mx, "mx-")
	EWOK_TW_SCALE_LIST(my, "my-")
	EWOK_TW_SCALE_LIST(mt, "mt-")
	EWOK_TW_SCALE_LIST(mr, "mr-")
	EWOK_TW_SCALE_LIST(mb, "mb-")
	EWOK_TW_SCALE_LIST(ml, "ml-")
	EWOK_TW_SCALE_LIST(gap, "gap-")
	EWOK_TW_SCALE_LIST(w, "w-")
	EWOK_TW_SCALE_LIST(h, "h-")
	EWOK_TW_SCALE_LIST(size, "size-")
	EWOK_TW_SCALE_LIST(min_w, "min-w-")
	EWOK_TW_SCALE_LIST(min_h, "min-h-")
	EWOK_TW_SCALE_LIST(max_w, "max-w-")
	EWOK_TW_SCALE_LIST(max_h, "max-h-")
	EWOK_TW_SCALE_LIST(top, "top-")
	EWOK_TW_SCALE_LIST(right, "right-")
	EWOK_TW_SCALE_LIST(bottom, "bottom-")
	EWOK_TW_SCALE_LIST(left, "left-")

#undef EWOK_TW_SCALE_LIST
#undef EWOK_TW_SCALE_ONE

	/* State and responsive variants: .hover([](Tw& s) { s.bg("blue-600"); }) */
	template <typename F> Derived& hover(F fn) { return variant("hover:", fn); }
	template <typename F> Derived& active(F fn) { return variant("active:", fn); }
	template <typename F> Derived& focus(F fn) { return variant("focus:", fn); }
	template <typename F> Derived& disabled(F fn) { return variant("disabled:", fn); }
	template <typename F> Derived& dark(F fn) { return variant("dark:", fn); }
	template <typename F> Derived& first(F fn) { return variant("first:", fn); }
	template <typename F> Derived& last(F fn) { return variant("last:", fn); }
	template <typename F> Derived& odd(F fn) { return variant("odd:", fn); }
	template <typename F> Derived& even(F fn) { return variant("even:", fn); }
	template <typename F> Derived& indeterminate(F fn) { return variant("indeterminate:", fn); }
	template <typename F> Derived& selected(F fn) { return variant("selected:", fn); }
	template <typename F> Derived& expanded(F fn) { return variant("aria-expanded:", fn); }
	template <typename F> Derived& pressed(F fn) { return variant("aria-pressed:", fn); }
	template <typename F> Derived& checked(F fn) { return variant("checked:", fn); }
	template <typename F> Derived& focus_visible(F fn) { return variant("focus-visible:", fn); }
	template <typename F> Derived& focus_within(F fn) { return variant("focus-within:", fn); }
	template <typename F> Derived& sm(F fn) { return variant("sm:", fn); }
	template <typename F> Derived& md(F fn) { return variant("md:", fn); }
	template <typename F> Derived& lg(F fn) { return variant("lg:", fn); }
	template <typename F> Derived& xl(F fn) { return variant("xl:", fn); }
	template <typename F> Derived& xxl(F fn) { return variant("2xl:", fn); }
};

class StyleWriter : public StyleOps<StyleWriter> {
	Widget* widget_;
	std::string prefix_;
public:
	using Prefix = StyleWriter;

	StyleWriter(Widget* widget = NULL, const std::string& prefix = std::string())
		: widget_(widget), prefix_(prefix) {}

	Widget* targetWidget() const { return widget_; }
	std::string prefix() const { return prefix_; }

	void writeToken(const char* token) {
		if(widget_ == NULL)
			return;
		std::string full = prefix_;
		full += token;
		widget_->addClass(full.c_str());
	}
};

/* Alias used in style closures: .hover([](Tw& s) { s.bg("blue-600"); }) */
using Tw = StyleWriter;

class Element : public StyleOps<Element> {
public:
	struct Node {
		Widget* widget;
		bool adopted;
		explicit Node(Widget* w): widget(w), adopted(false) {}
		~Node() {
			if(widget != NULL && !adopted)
				delete widget;
		}
	};

	using Prefix = StyleWriter;

	explicit Element(Widget* widget = NULL)
		: node(widget != NULL ? std::make_shared<Node>(widget) : std::shared_ptr<Node>()) {}

	const char* styleTypeName() const {
		Widget* w = targetWidget();
		return w != NULL ? w->styleType() : NULL;
	}

	Widget* targetWidget() const { return node ? node->widget : NULL; }
	Widget* widget() const { return targetWidget(); }
	std::string prefix() const { return std::string(); }

	template <typename T>
	T* widgetAs() const { return static_cast<T*>(targetWidget()); }

	void writeToken(const char* token) {
		Widget* w = targetWidget();
		if(w != NULL)
			w->addClass(token);
	}

	/* Container tree construction. Takes a handle by value so temporaries work:
	 * .child(label("Hi").text_xl()). */
	Element& child(Element child) {
		Widget* parent = targetWidget();
		Widget* w = child.targetWidget();
		if(parent != NULL && w != NULL && parent->isContainer()) {
			child.node->adopted = true;
			static_cast<Container*>(parent)->add(w);
		}
		return *this;
	}

	template <typename... Args>
	Element& children(Args... args) {
		int unpack[] = {0, (child(args), 0)...};
		(void)unpack;
		return *this;
	}

	Element& id(const char* name) {
		Widget* w = targetWidget();
		if(w != NULL)
			w->setName(name);
		return *this;
	}

	Element& name(const char* value) { return id(value); }

	template <typename F>
	Element& when(bool condition, F fn) {
		if(condition)
			fn(*this);
		return *this;
	}

	template <typename F>
	Element& styled(F fn) {
		fn(*this);
		return *this;
	}

	Element& on_click(const std::function<void()>& fn) {
		Widget* w = targetWidget();
		if(w != NULL)
			w->setOnClick(fn);
		return *this;
	}

	Element& disable() {
		Widget* w = targetWidget();
		if(w != NULL)
			w->disable();
		return *this;
	}

	Element& enable() {
		Widget* w = targetWidget();
		if(w != NULL)
			w->enable();
		return *this;
	}

	/* Transfer ownership to WidgetWin/RootWidget or a manual container. */
	Widget* release() {
		if(!node)
			return NULL;
		node->adopted = true;
		return node->widget;
	}

private:
	std::shared_ptr<Node> node;
};

/* Element factories mirroring EWUI's div()/label()/button()/input(). */
inline Element div() { return Element(new Container()); }
inline Element root() { return Element(new RootWidget()); }
inline Element blank() { return Element(new Blank()); }
inline Element label(const std::string& text = std::string()) { return Element(new Label(text)); }
inline Element button(const std::string& text = std::string()) { return Element(new LabelButton(text)); }
inline Element input(const std::string& text = std::string()) {
	Element e(new EditLine());
	EditLine* edit = static_cast<EditLine*>(e.widget());
	if(edit != NULL && !text.empty())
		edit->setContent(text);
	return e;
}
inline Element checkbox(const std::string& text = std::string()) { return Element(new Checkbox(text)); }
inline Element radio(const std::string& text = std::string()) { return Element(new Radio(text)); }
inline Element radioGroup() { return Element(new RadioGroup()); }
inline Element toggle(const std::string& text = std::string()) { return Element(new Toggle(text)); }
inline Element toggleGroup() { return Element(new ToggleGroup()); }
inline Element progress(float value = 0) { return Element(new Progress(value)); }
inline Element collapsible() { return Element(new Collapsible()); }
inline Element accordion() { return Element(new Accordion()); }
inline Element accordionItem(const std::string& value = std::string(),
		const std::string& title = std::string()) { return Element(new AccordionItem(value, title)); }
inline Element tabs() { return Element(new Tabs()); }
inline Element tab(const std::string& text = std::string()) { return Element(new Tab(text)); }
inline Element avatar(const std::string& name = std::string(),
		const std::string& src = std::string()) { return Element(new Avatar(name, src)); }
inline Element avatarGroup() { return Element(new AvatarGroup()); }
inline Element link(const std::string& text = std::string(),
		const std::string& href = std::string()) { return Element(new Link(text, href)); }
inline Element numberInput(int value = 0, int minValue = 0,
		int maxValue = 100, int step = 1) { return Element(new NumberInput(value, minValue, maxValue, step)); }
inline Element otpInput(int count = 6, const std::string& value = std::string()) {
	return Element(new OtpInput(count, value));
}
inline Element pagination(int pages = 1, int page = 1) { return Element(new Pagination(pages, page)); }
inline Element toolbar() { return Element(new Toolbar()); }
inline Element toolbarGroup() { return Element(new ToolbarGroup()); }
inline Element toolbarSeparator(bool horizontal = false) { return Element(new ToolbarSeparator(horizontal)); }
inline Element titleBar(const std::string& title = std::string(),
		const std::string& subtitle = std::string()) { return Element(new TitleBar(title, subtitle)); }
inline Element toast(const std::string& message = std::string(), int lifeMs = 0) { return Element(new Toast(message, lifeMs)); }
inline Element toastStack(int limit = 3) { return Element(new ToastStack(limit)); }
inline Element canvas() { return Element(new Canvas()); }
inline Element markdown(const std::string& text = std::string()) { return Element(new Markdown(text)); }

}

#endif
