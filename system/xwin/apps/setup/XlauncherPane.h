#ifndef SETUP_XLAUNCHER_PANE_H
#define SETUP_XLAUNCHER_PANE_H

#include "SetupUI.h"
#include "SetupStore.h"
#include <Widget/Widget.h>

namespace Ewok {

/* logical (pre-hidpi) pixel bounds of the dock item/icon sliders */
#define LAUNCHER_ITEM_MIN  40
#define LAUNCHER_ITEM_MAX  112
#define LAUNCHER_ICON_MIN  16
#define LAUNCHER_ICON_MAX  96

/* live dock mock: paints sample app tiles at the pending item and icon
   sizes, so the page shows how large the launcher's dock will be */
class DockPreview: public Widget {
	uint32_t itemSize;  /* logical pixels */
	uint32_t iconSize;  /* logical pixels */
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	DockPreview();
	/* adopt pending values without scheduling a repaint (the owner pane
	   syncs us inside its own onRepaint, children draw after it) */
	void syncConf(uint32_t item, uint32_t icon);
	void setConf(uint32_t item, uint32_t icon);
};

/* Launcher page: dock item and icon size with a live preview, Apply.
   Settings persist to .setup/xlauncher/config.json; the running xlauncher
   overlays them onto its own /usr/x/xlauncher/xlauncher.json defaults and
   resizes its dock as soon as the file changes. */
class XlauncherPane: public Pane {
	DockPreview* preview;
	RoundSlider* itemSl;
	RoundSlider* iconSl;
	PaneButton* applyBtn;
	xlauncher_conf_t conf;
	bool loaded;

	void loadConf();
	void applyConf();

	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	XlauncherPane();
	void activate();
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif
