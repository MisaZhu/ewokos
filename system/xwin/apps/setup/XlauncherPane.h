#ifndef SETUP_XLAUNCHER_PANE_H
#define SETUP_XLAUNCHER_PANE_H

#include "SetupUI.h"
#include "SetupStore.h"
#include <Widget/Widget.h>
#include <WidgetEx/ComboBox.h>

namespace Ewok {

/* logical (pre-hidpi) pixel bounds of the launcher item/icon sliders;
   the toolbar form may be as short as 24, the dock keeps 40 */
#define LAUNCHER_ITEM_MIN  40
#define LAUNCHER_TOOLBAR_ITEM_MIN  24
#define LAUNCHER_ITEM_MAX  112
#define LAUNCHER_ICON_MIN  16
#define LAUNCHER_ICON_MAX  96
/* sensible starting sizes each form returns to when selected */
#define LAUNCHER_ITEM_DEF  64
#define LAUNCHER_ICON_DEF  48
#define LAUNCHER_TOOLBAR_ITEM_DEF  32
#define LAUNCHER_TOOLBAR_ICON_DEF  24

/* live launcher mock: paints sample app tiles at the pending form, item
   and icon sizes, so the page shows how large the dock/toolbar will be */
class DockPreview: public Widget {
	uint32_t mode;      /* xlauncher_mode_t */
	uint32_t itemSize;  /* logical pixels */
	uint32_t iconSize;  /* logical pixels */
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	DockPreview();
	/* adopt pending values without scheduling a repaint (the owner pane
	   syncs us inside its own onRepaint, children draw after it) */
	void syncConf(uint32_t mode, uint32_t item, uint32_t icon);
	void setConf(uint32_t mode, uint32_t item, uint32_t icon);
};

/* Launcher page: form (dock / bottom toolbar), item and icon size with a
   live preview, Apply. Settings persist to .setup/xlauncher/config.json;
   the running xlauncher overlays them onto its own
   /usr/x/xlauncher/xlauncher.json defaults and restyles its window as soon
   as the file changes. */
class XlauncherPane: public Pane {
	DockPreview* preview;
	ComboBox* modeCombo;
	RoundSlider* itemSl;
	RoundSlider* iconSl;
	PaneButton* applyBtn;
	xlauncher_conf_t conf;
	uint32_t pendingMode; /* form the sliders/preview are showing */
	bool loaded;

	void loadConf();
	void applyConf();
	void setMode(uint32_t mode);

	static void modePick(ComboBox* box, int32_t index, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	XlauncherPane();
	void activate();
	void deactivate();
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif
