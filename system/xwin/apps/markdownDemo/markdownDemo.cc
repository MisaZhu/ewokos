/* Markdown Demo: showcase of the Widget++ Markdown widget.
 *
 * Loads res/demo.md and renders it with headings, emphasis, lists, task
 * lists, tables, block quotes, fenced code, PNG/SVG images, an inline
 * ```svg diagram, inline math and display math formulas.
 */
#include <Widget/Ewui.h>
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/TitleBar.h>
#include <Widget/Markdown.h>
#include <x++/X.h>
#include <stdio.h>
#include <string>
using namespace Ewok;

static string readTextFile(const string& path) {
	FILE* fp = fopen(path.c_str(), "rb");
	if(fp == NULL)
		return string();
	string out;
	char buf[4096];
	size_t n;
	while((n = fread(buf, 1, sizeof(buf), fp)) > 0)
		out.append(buf, n);
	fclose(fp);
	return out;
}

int main(int argc, char** argv) {
	(void)argc;
	(void)argv;
	X x;
	WidgetWin win;

	string demoPath = X::getResFullName("demo.md");
	string resDir = demoPath;
	size_t slash = resDir.rfind('/');
	if(slash != string::npos)
		resDir = resDir.substr(0, slash);
	string doc = readTextFile(demoPath);
	if(doc.empty())
		doc = "# Markdown Demo\n\nCould not load `res/demo.md`.";

	Element view = root().flex().flex_col().gap_3().p_4().size_full().bg("slate-100");
	Element bar = titleBar("Markdown Widget", "CommonMark · GFM · TeX math · SVG diagrams")
		.h_12().px_4().rounded_2xl().bg("slate-800").text_color("white");

	Element mdEl = markdown(doc).flex_1().w_full().rounded_2xl().bg("white").p_6();
	Markdown* md = mdEl.widgetAs<Markdown>();
	md->setBasePath(resDir);
	md->setFontSize(15);

	view.children(bar, mdEl);
	win.setRoot(static_cast<RootWidget*>(view.release()));
	win.open(&x, -1, -1, -1, X::hidpiSize(620), X::hidpiSize(430),
			"Markdown Demo", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(16);
	widgetXRun(&x, &win);
	return 0;
}
