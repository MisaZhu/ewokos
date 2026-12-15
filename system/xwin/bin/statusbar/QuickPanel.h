#ifndef STATUSBAR_QUICKPANEL_HH
#define STATUSBAR_QUICKPANEL_HH

#include <WidgetEx/Popup.h>

namespace Ewok {

class BrightnessSlider;
class WifiRow;

/*quick panel dropped below the battery widget: brightness slider row +
  wifi state row. Opens on a battery click, hides on any click outside
  (Popup closes itself on unfocus) or on another battery click.*/
class QuickPanel: public Popup {
	BrightnessSlider* slider;
	WifiRow* wifiRow;
	bool needInit;

	void initBrightness();
	void applyBrightness();

protected:
	void onBuild();
	void onShow();
	void onTimer(uint32_t timerFPS, uint32_t timerSteps);

public:
	QuickPanel();

	bool shown();

	/*drop the panel right below the bar, right edge aligned with the
	  battery widget that was clicked*/
	void toggle(Widget* anchor);
};

}

#endif