#ifndef SETUP_X_PANE_H
#define SETUP_X_PANE_H

#include "SetupUI.h"
#include <Widget/SwitchButton.h>
#include <WidgetEx/FileDialog.h>
#include <x/xcntl.h>
#include <string>

namespace Ewok {

/* X Server page: the x.json server config (HiDPI + scale, boot logo,
   async present). Reads and writes go through xserverd
   (X_DCNTL_GET_CONF / SET_CONF): /etc/x/x.json is daemon-writable only,
   the session user has no W permission on it. The theme pack selector
   lives on the Appearance page and the WM selector on the Window
   Manager page; Apply here preserves both keys. Display and render
   changes take effect on the next X server restart. */
class XPane: public Pane {
	SwitchButton* hidpiSw;
	RoundSlider* scaleSl;
	PaneButton* logoBtn;
	SwitchButton* fpsSw;
	PaneButton* applyBtn;

	FileDialog* fileDialog;
	x_conf_info_t conf;
	bool loaded;
	std::string status;

	void loadConf();
	void applyConf();

	static void logoClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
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