/* Showcase for the Widget++ controls aligned with NSH element semantics. */
#include <Widget/Ewui.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <stdio.h>
using namespace Ewok;

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	X x;
	WidgetWin win;

	Element view = root().flex().flex_col().p_6().gap_4().size_full()
		.bg("slate-100").dark([](Tw& s) { s.bg("slate-900"); });

	Element title = titleBar("Widget Gallery", "NSH-aligned controls")
		.h_12().rounded_xl().bg("slate-800").text_color("white").px_4();
	Element tabList = Ewok::tabs().flex().flex_row().gap_2().h_10();
	const char* tabNames[] = {"General", "Input", "Advanced"};
	Element firstTab = tab(tabNames[0]).flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element secondTab = tab(tabNames[1]).flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element thirdTab = tab(tabNames[2]).flex_1().h_full().rounded_lg().text_sm().font_semibold()
		.bg("white").text_color("slate-600")
		.selected([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Tabs* tabsW = tabList.widgetAs<Tabs>();
	tabsW->setSelected(0);
	Element statusLabel = label("Active tab: General")
		.h_6().text_left().text_sm().text_color("slate-600");
	Label* statusPtr = statusLabel.widgetAs<Label>();
	tabsW->setOnChange([tabsW, statusPtr](int index) {
		tabsW->setSelected(index);
		const char* names[] = {"General", "Input", "Advanced"};
		string text = "Active tab: ";
		text += names[index];
		statusPtr->setLabel(text);
	});
	tabList.children(firstTab, secondTab, thirdTab);

	Element row1 = div().flex().flex_row().gap_6().h_10();
	Element check = checkbox("Accept terms").h_full().text_sm().text_color("slate-800");
	Checkbox* checkW = check.widgetAs<Checkbox>();
	checkW->setChecked(true);
	Element radiosEl = Ewok::radioGroup().flex().flex_row().gap_4().h_full();
	Element r1 = radio("Alpha").h_full().text_sm().text_color("slate-800");
	Element r2 = radio("Beta").h_full().text_sm().text_color("slate-800");
	Element r3 = radio("Gamma").h_full().text_sm().text_color("slate-800");
	radiosEl.children(r1, r2, r3);
	radiosEl.widgetAs<RadioGroup>()->setSelected(0);
	row1.children(check, radiosEl);

	Element progressBar = Ewok::progress(45).h_4().rounded_full().bg("slate-300");
	static_cast<Progress*>(progressBar.widget())->setIndicatorClass("bg-indigo-500 rounded-full");

	Element row2 = div().flex().flex_row().gap_4().h_10();
	Element num = numberInput(12, 0, 100, 2).flex_1().h_full();
	NumberInput* ni = num.widgetAs<NumberInput>();
	ni->getEdit()->setClass("h-full rounded-lg bg-white text-slate-800 px-2");
	ni->getMinusButton()->setClass("h-full rounded-l-lg bg-slate-200 text-slate-700");
	ni->getPlusButton()->setClass("h-full rounded-r-lg bg-slate-200 text-slate-700");
	Element otp = otpInput(6).flex_1().h_full().text_color("slate-800");
	Element pages = pagination(8, 3).flex_1().h_full();
	row2.children(num, otp, pages);

	Element row3 = div().flex().flex_row().gap_4().items_center().h_10();
	Element av = avatar("Misa", "").w_12().h_10().rounded_full().bg("indigo-500").text_color("white");
	Element linkEl = Ewok::link("NSH elements reference", "https://nsh.dev/zh-CN/elements/")
		.flex_1().h_full().text_sm().text_color("indigo-600");
	Element toggles = div().flex().flex_row().gap_2().h_full();
	Element tg1 = toggle("Bold").h_full().px_4().rounded_lg().text_sm().bg("white").text_color("slate-700")
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	Element tg2 = toggle("Italic").h_full().px_4().rounded_lg().text_sm().bg("white").text_color("slate-700")
		.pressed([](Tw& s) { s.bg("indigo-500").text_color("white"); });
	toggles.children(tg1, tg2);
	row3.children(av, linkEl, toggles);

	Element footer = label("Widget++ controls aligned with the NSH element reference.")
		.h_6().text_left().text_xs().text_color("slate-500");

	view.children(title, tabList, statusLabel, row1, progressBar, row2, row3, footer);

	win.setRoot(static_cast<RootWidget*>(view.release()));
	win.open(&x, -1, -1, -1, X::hidpiSize(480), X::hidpiSize(340),
			"Widget Gallery", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(16);
	widgetXRun(&x, &win);
	return 0;
}
