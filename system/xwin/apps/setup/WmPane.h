#ifndef SETUP_WM_PANE_H
#define SETUP_WM_PANE_H

#include "SetupUI.h"
#include <Widget/LabelButton.h>
#include <Widget/RoundLabelButton.h>
#include <Widget/Image.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/FileDialog.h>
#include <x/xtheme.h>

namespace Ewok {

/* Window Manager page: desktop wallpaper/color, frame colors/font and
   shape sliders (corner radius, title height, frame width, shadow), live
   wallpaper preview, Apply. Logic ported from xwm_theme
   (X_DCNTL_*_XWM_THEME). */
class WmPane: public Pane {
	Image* preview;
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
	xwm_theme_t themeCopy;
	bool loaded;

	void loadTheme();
	void applyTheme();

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