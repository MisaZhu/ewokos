#ifndef SETUP_THEME_PANE_H
#define SETUP_THEME_PANE_H

#include "SetupUI.h"
#include <Widget/LabelButton.h>
#include <Widget/RoundLabelButton.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <x/xtheme.h>

namespace Ewok {

/* Appearance page: system theme colors + font, live preview, Apply.
   Logic ported from xtheme (X_DCNTL_GET/SET_THEME on xserverd). */
class ThemePane: public Pane {
	ColorSwatch* swatches[4]; /* bg, fg, docBG, docFG */
	RoundLabelButton* fontBtn;
	LabelButton* applyBtn;
	ColorDialog* colorDialog;
	FontDialog* fontDialog;
	x_theme_t themeCopy;
	bool loaded;

	void loadTheme();
	void applyTheme();
	void previewColor(int idx, uint32_t color);

	static void swatchClick(Widget* wd, xevent_t* evt, void* arg);
	static void fontClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	ThemePane(ColorDialog* cd, FontDialog* fd);
	void activate();
	bool handleDialog(XWin* from, int res, void* arg);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif