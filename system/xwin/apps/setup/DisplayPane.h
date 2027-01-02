#ifndef SETUP_DISPLAY_PANE_H
#define SETUP_DISPLAY_PANE_H

#include "SetupUI.h"
#include <WidgetEx/ComboBox.h>
#include <string>
#include <vector>

namespace Ewok {

/* Display page: auto screen-off timeout and panel brightness. Settings
   live in powerd (/dev/power0 "screen ..."): powerd persists them in
   /etc/powerd.screen and drives fbdisplayd's brightness command. */
class DisplayPane: public Pane {
	ComboBox* sleepCombo;
	RoundSlider* brightSl;
	PaneButton* applyBtn;

	std::vector<uint32_t> sleepSecs;
	std::string status;

	void loadScreen();
	void applyScreen();

	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	DisplayPane();
	void activate();
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif
