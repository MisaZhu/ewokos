#ifndef SETUP_THEME_PANE_H
#define SETUP_THEME_PANE_H

#include "SetupUI.h"
#include <Widget/LabelButton.h>
#include <Widget/RoundLabelButton.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/ComboBox.h>
#include <x/xtheme.h>
#include <vector>
#include <string>

namespace Ewok {

/* Appearance page: the x server theme pack selector at the top, then
   system theme colors + font, live preview, Apply. Pack selection goes
   through xserverd SET_CONF (theme key); colors/font use GET/SET_THEME. */
class ThemePane: public Pane {
	ComboBox* themeCombo;
	ColorSwatch* swatches[4]; /* bg, fg, docBG, docFG */
	PaneButton* fontBtn;
	PaneButton* applyBtn;
	ColorDialog* colorDialog;
	FontDialog* fontDialog;
	std::vector<std::string> themeNames;
	x_theme_t themeCopy;
	bool loaded;

	void loadTheme();
	void applyTheme();
	void previewColor(int idx, uint32_t color);
	void selectTheme(const char* name);

	static void themePick(ComboBox* box, int32_t index, void* arg);
	static void swatchClick(Widget* wd, xevent_t* evt, void* arg);
	static void fontClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	ThemePane(ColorDialog* cd, FontDialog* fd);
	void activate();
	void deactivate();
	bool handleDialog(XWin* from, int res, void* arg);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif