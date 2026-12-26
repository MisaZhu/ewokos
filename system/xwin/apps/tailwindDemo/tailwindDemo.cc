/* Tailwind CSS + EWUI-style Widget++ demo.
 *
 * Every control below is a normal Widget++ widget. The chained methods append
 * Tailwind utility classes and state variants, resolved by Widget++ at paint
 * time. No global X server change or external CSS parser is required.
 */
#include <Widget/Ewui.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <stdio.h>

using namespace Ewok;

static Element makeCard() {
	return div().flex().flex_col().gap_4().p_6().rounded_2xl().flex_1()
		.bg("white").dark([](Tw& s) { s.bg("slate-800"); })
		.border().border_color("slate-200").dark([](Tw& s) { s.border_color("slate-700"); })
		.shadow_lg();
}

static Element makeButton(const char* caption) {
	return button(caption).flex_1().h_12().rounded_xl().text_color("white")
		.font_semibold().text_lg()
		.bg("indigo-500")
		.hover([](Tw& s) { s.bg("indigo-400"); })
		.active([](Tw& s) { s.bg("indigo-600"); })
		.focus([](Tw& s) { s.border_2().border_color("indigo-300"); });
}

static Element makeChip(const char* name, const char* hoverName) {
	return div().flex_1().h_full().rounded_lg().bg(name)
		.hover([hoverName](Tw& s) { s.bg(hoverName); });
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;

	X x;
	WidgetWin win;

	Element view = root().flex().flex_col().size_full().p_8().gap_4()
		.bg("slate-100").dark([](Tw& s) { s.bg("slate-900"); });
	RootWidget* rootWidget = static_cast<RootWidget*>(view.widget());

	int count = 0;

	/* Header: one flex row with a title on the left and the theme toggle. */
	Element title = label("Widget++  ×  Tailwind CSS")
		.flex_1().h_full().text_left().text_3xl().font_bold().text_color("slate-900")
		.dark([](Tw& s) { s.text_color("white"); });

	Element themeButton = button("Toggle theme").w_56().h_12().text_lg().rounded_lg()
		.bg("white").dark([](Tw& s) { s.bg("slate-800"); })
		.border().border_color("slate-300").dark([](Tw& s) { s.border_color("slate-600"); })
		.text_color("slate-700").dark([](Tw& s) { s.text_color("slate-200"); })
		.font_semibold()
		.hover([](Tw& s) { s.bg("slate-200").dark([](Tw& t) { t.bg("slate-700"); }); })
		.on_click([&rootWidget]() { rootWidget->setStyleTheme(!rootWidget->isStyleDark()); });

	Element headerRow = div().flex().flex_row().items_center().justify_between().gap_4().h_16();
	headerRow.child(title).child(themeButton);

	/* Counter card. */
	Element counterTitle = label("COUNTER")
		.h_6().text_left().text_sm().font_semibold().text_color("slate-500")
		.dark([](Tw& s) { s.text_color("slate-400"); });
	Element counterValue = label("0")
		.h_24().text_left().text_6xl().font_bold().text_color("indigo-600")
		.dark([](Tw& s) { s.text_color("indigo-400"); });
	Label* countLabel = counterValue.widgetAs<Label>();

	auto refreshCount = [&count, countLabel]() {
		char buf[32];
		snprintf(buf, sizeof(buf), "%d", count);
		countLabel->setLabel(buf);
	};

	Element minus = makeButton("−").on_click([&count, &refreshCount]() {
		--count;
		refreshCount();
	});
	Element plus = makeButton("+").on_click([&count, &refreshCount]() {
		++count;
		refreshCount();
	});
	Element reset = makeButton("Reset").on_click([&count, &refreshCount]() {
		count = 0;
		refreshCount();
	});

	Element buttonRow = div().flex().flex_row().gap_3().h_12();
	buttonRow.children(minus, plus, reset);

	Element hint = label("Hover, press and dark variants update live.")
		.h_10().text_left().text_sm().text_color("slate-500")
		.dark([](Tw& s) { s.text_color("slate-400"); });

	Element counterCard = makeCard();
	counterCard.children(counterTitle, counterValue, buttonRow, hint);

	/* Palette card. */
	Element paletteTitle = label("PALETTE & STATES")
		.h_6().text_left().text_sm().font_semibold().text_color("slate-500")
		.dark([](Tw& s) { s.text_color("slate-400"); });

	Element swatches = div().flex().flex_row().gap_2().h_10();
	swatches.children(
		makeChip("sky-500", "sky-400"),
		makeChip("emerald-500", "emerald-400"),
		makeChip("amber-500", "amber-400"),
		makeChip("rose-500", "rose-400"),
		makeChip("violet-500", "violet-400")
	);

	Element gradientBar = div().h_12().rounded_xl()
		.bg_gradient_to_r().from("indigo-500").via("violet-500").to("sky-500");

	Element disabledButton = button("Disabled").flex_1().h_12().rounded_xl()
		.bg("blue-500").text_color("white").font_semibold()
		.disabled([](Tw& s) { s.opacity(40); })
		.disable();

	Element hoverButton = button("Hover me").flex_1().h_12().rounded_xl()
		.bg("slate-200").dark([](Tw& s) { s.bg("slate-700"); })
		.text_color("slate-800").dark([](Tw& s) { s.text_color("slate-100"); })
		.font_semibold()
		.hover([](Tw& s) { s.bg("emerald-500").text_color("white"); });

	Element stateRow = div().flex().flex_row().gap_3().h_12();
	stateRow.children(hoverButton, disabledButton);

	Element cardNote = label("EWUI builders · Tailwind utilities")
		.h_10().text_left().text_sm().text_color("slate-600")
		.dark([](Tw& s) { s.text_color("slate-300"); });

	Element paletteCard = makeCard();
	paletteCard.children(paletteTitle, swatches, gradientBar, stateRow, cardNote);

	Element main = div().flex().flex_row().gap_6().flex_1();
	main.children(counterCard, paletteCard);

	Element footer = label("Resize the window — spacing, flex, colors and states come from Widget++ Tailwind styles.")
		.h_6().text_left().text_xs().text_color("slate-500")
		.dark([](Tw& s) { s.text_color("slate-400"); });

	/* Assemble the view. */
	view.children(headerRow, main, footer);

	win.setRoot(static_cast<RootWidget*>(view.release()));
	win.open(&x, -1, -1, -1, X::hidpiSize(480), X::hidpiSize(340),
			"Widget++ Tailwind Demo", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(16);
	widgetXRun(&x, &win);
	return 0;
}
