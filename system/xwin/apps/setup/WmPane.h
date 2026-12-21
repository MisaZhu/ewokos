#ifndef SETUP_WM_PANE_H
#define SETUP_WM_PANE_H

#include "SetupUI.h"
#include <Widget/LabelButton.h>
#include <Widget/RoundLabelButton.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/FileDialog.h>
#include <WidgetEx/Menu.h>
#include <x/xtheme.h>
#include <vector>
#include <string>

namespace Ewok {

/* Window Manager page: the running WM selector at the top, then desktop
   wallpaper/color, frame colors/font and shape sliders (corner radius,
   title height, frame width, shadow), live wallpaper preview, Apply.
   WM selection goes through xserverd SET_CONF (xwm key); the theme
   tweaks use X_DCNTL_*_XWM_THEME. */
class WmPane: public Pane {
	PaneButton* wmBtn;
	WallPreview* preview;
	PaneButton* wallBtn;
	ColorSwatch* desktopSw;
	ColorSwatch* frameBgSw;
	ColorSwatch* frameFgSw;
	PaneButton* fontBtn;
	RoundSlider* roundSl;
	RoundSlider* titleSl;
	RoundSlider* frameSl;
	RoundSlider* shadowSl;
	PaneButton* applyBtn;

	ColorDialog* colorDialog;
	FontDialog* fontDialog;
	FileDialog* fileDialog;
	Menu* menu;
	std::vector<std::string> wmNames;
	xwm_theme_t themeCopy;
	bool loaded;

	void loadTheme();
	void applyTheme();
	void popupWmMenu(Widget* anchor);
	void selectWm(const char* name);

	static void wmClick(Widget* wd, xevent_t* evt, void* arg);
	static void wmMenuPick(MenuItem* item, void* arg);
	static void swatchClick(Widget* wd, xevent_t* evt, void* arg);
	static void fontClick(Widget* wd, xevent_t* evt, void* arg);
	static void wallClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	WmPane(ColorDialog* cd, FontDialog* fd, FileDialog* fild);
	void activate();
	bool handleDialog(XWin* from, int res, void* arg);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif