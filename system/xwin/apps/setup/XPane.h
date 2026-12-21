#ifndef SETUP_X_PANE_H
#define SETUP_X_PANE_H

#include "SetupUI.h"
#include <Widget/SwitchButton.h>
#include <WidgetEx/FileDialog.h>
#include <WidgetEx/Menu.h>
#include <x/xcntl.h>
#include <vector>
#include <string>

namespace Ewok {

/* X Server page: the x.json server config (theme pack, window manager,
   HiDPI + scale, boot logo, async present). Reads and writes go through
   xserverd (X_DCNTL_GET_CONF / SET_CONF): /etc/x/x.json is daemon-writable
   only, the session user has no W permission on it. Theme and WM apply
   live; the rest takes effect on the next X server restart. */
class XPane: public Pane {
	PaneButton* themeBtn;
	PaneButton* xwmBtn;
	SwitchButton* hidpiSw;
	RoundSlider* scaleSl;
	PaneButton* logoBtn;
	SwitchButton* fpsSw;
	PaneButton* applyBtn;

	FileDialog* fileDialog;
	Menu* menu;
	std::vector<std::string> themeNames;
	std::vector<std::string> xwmNames;
	x_conf_info_t conf;
	bool loaded;
	std::string status;

	void loadConf();
	void applyConf();
	void popupMenu(Widget* anchor, bool themes);

	static void themeClick(Widget* wd, xevent_t* evt, void* arg);
	static void xwmClick(Widget* wd, xevent_t* evt, void* arg);
	static void logoClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
	static void themeMenuPick(MenuItem* item, void* arg);
	static void xwmMenuPick(MenuItem* item, void* arg);
protected:
	void onLayout();
public:
	XPane(FileDialog* fild);
	void activate();
	bool handleDialog(XWin* from, int res, void* arg);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif