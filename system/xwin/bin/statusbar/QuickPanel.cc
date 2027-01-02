#include "QuickPanel.h"
#include <Widget/Blank.h>
#include <Widget/Label.h>
#include <Widget/Slider.h>
#include <x++/X.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <ewoksys/vdevice.h>
#include <graph/graph_ex.h>
#include <tinyjson/tinyjson.h>
#include <string>

using namespace Ewok;

#define PANEL_W       240
#define PANEL_ROW_H   32
#define PANEL_PAD     4
#define PANEL_H       (PANEL_PAD*2 + PANEL_ROW_H*2)

/*the AMOLED goes fully black at DCS level 0, which would leave no visible
  UI to slide back up; keep a floor so the panel always stays readable*/
#define BRIGHTNESS_MIN 8
#define BRIGHTNESS_MAX 255
#define BRIGHTNESS_RANGE (BRIGHTNESS_MAX - BRIGHTNESS_MIN + 1)

static const char* DISP_DEV = "/dev/disp0";
static const char* WLAN_DEV = "/dev/wl0";

/*map rssi(dBm) to 0..4 bars, same steps as xwifi's list icon*/
static int32_t rssiLevel(int32_t rssi) {
	if(rssi == 0)
		return 0;
	if(rssi >= -50)
		return 4;
	if(rssi >= -60)
		return 3;
	if(rssi >= -70)
		return 2;
	return 1;
}

namespace Ewok {

class BrightnessSlider: public Slider {
	Label* pctLabel;
public:
	int pending; /*level waiting to be sent to the panel driver, -1 = none*/
	int applied; /*last level sent (or read back), -1 = unknown*/

	BrightnessSlider(): Slider(true), pctLabel(NULL), pending(-1), applied(-1) {
		setRange(BRIGHTNESS_RANGE);
	}

	void setPctLabel(Label* label) { pctLabel = label; }

	int level() { return (int)getValue() + BRIGHTNESS_MIN; }

	void setLevel(int lv) {
		if(lv < BRIGHTNESS_MIN)
			lv = BRIGHTNESS_MIN;
		if(lv > BRIGHTNESS_MAX)
			lv = BRIGHTNESS_MAX;
		applied = lv;
		setValue(lv - BRIGHTNESS_MIN);
	}

protected:
	/*round knob instead of the stock rounded-square handle: the pos rect
	  is already square (w == slider height), so inscribe a 3D circle*/
	void drawPos(graph_t* g, XTheme* theme, const grect_t& r) {
		int32_t rad = (r.w < r.h ? r.w : r.h) / 2;
		int32_t cx = r.x + r.w/2;
		int32_t cy = r.y + r.h/2;
		uint32_t base = theme->basic.bgColor;
		graph_fill_circle_3d(g, cx, cy, rad, X::hidpiSize(2), base, false);
		/*deep lit rim: shading a darker base keeps the light-axis gradient
		  but pushes the shadow side well below the track colour, so the
		  edge stands out without flattening into a solid outline*/
		graph_circle_3d(g, cx, cy, rad, X::hidpiSize(2), graph_get_dark_color(base), false);
		graph_circle_3d(g, cx, cy, rad-X::hidpiSize(4), 1, base, true);
		/*soft specular towards the light gives the flat interior volume*/
		graph_fill_circle(g, cx-rad/3, cy-rad/3, rad/4, 0x2effffff);
		graph_fill_circle(g, cx-rad/3, cy-rad/3, rad/6, 0x44ffffff);
	}

	void onPosChange() {
		int lv = level();
		if(lv != applied)
			pending = lv;
		if(pctLabel != NULL) {
			char txt[12];
			snprintf(txt, sizeof(txt), "%d%%", lv*100/BRIGHTNESS_MAX);
			if(pctLabel->getLabel() != txt)
				pctLabel->setLabel(txt);
		}
	}

	/*the stock slider only drags its handle; a press anywhere on the track
	  should jump the brightness there and keep dragging from that spot*/
	bool onMouse(xevent_t* ev) {
		if(ev->state == MOUSE_STATE_DOWN) {
			int32_t max = area.w - area.h;
			if(max > 0) {
				gpos_t pos = getInsidePos(ev->value.mouse.x, ev->value.mouse.y);
				int32_t np = pos.x - area.h/2;
				if(np < 0)
					np = 0;
				if(np >= max)
					np = max - 1;
				setPos((uint32_t)np);
			}
		}
		return Slider::onMouse(ev);
	}
};

/*small sun glyph: filled core plus eight rays*/
class SunIcon: public Widget {
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		int32_t cx = r.x + r.w/2;
		int32_t cy = r.y + r.h/2;
		/*rays must fit the narrower axis, the row is taller than the cell*/
		int32_t half = (r.w < r.h ? r.w : r.h) / 2;
		int32_t core = half/3;
		int32_t r1 = core + X::hidpiSize(2);
		int32_t r2 = half - X::hidpiSize(1);
		uint32_t color = theme->basic.fgColor;
		graph_fill_circle(g, cx, cy, core, color);
		for(int i=0; i<8; i++) {
			static const int dx[8] = {0, 1, 1, 1, 0, -1, -1, -1};
			static const int dy[8] = {-1, -1, 0, 1, 1, 1, 0, -1};
			/*diagonal rays shortened so all tips sit on one circle*/
			int32_t k1 = (i%2) ? r1*7/10 : r1;
			int32_t k2 = (i%2) ? r2*7/10 : r2;
			graph_line(g, cx+dx[i]*k1, cy+dy[i]*k1, cx+dx[i]*k2, cy+dy[i]*k2, color);
		}
	}
public:
	SunIcon() { setAlpha(true); }
};

class WifiRow: public Widget {
	bool available;
	std::string state;
	std::string ssid;
	int32_t rssi;

	bool connected() { return available && state == "connected"; }

	/*wifi fan: two upward arcs over a dot, dimmed when not connected*/
	void drawIcon(graph_t* g, XTheme* theme, const grect_t& r) {
		uint32_t color = connected() ? theme->basic.fgColor : theme->basic.fgDisableColor;
		int32_t cx = r.x + X::hidpiSize(16);
		int32_t cy = r.y + r.h/2 + X::hidpiSize(6);
		graph_arc(g, cx, cy, X::hidpiSize(12), X::hidpiSize(2), 45, 135, color);
		graph_arc(g, cx, cy, X::hidpiSize(7), X::hidpiSize(2), 45, 135, color);
		graph_fill_circle(g, cx, cy - X::hidpiSize(1), X::hidpiSize(2), color);
	}

	void drawSignal(graph_t* g, XTheme* theme, const grect_t& r) {
		int32_t level = rssiLevel(rssi);
		const int32_t bars = 4;
		int32_t barW = X::hidpiSize(3);
		int32_t gap = X::hidpiSize(2);
		int32_t step = X::hidpiSize(3);
		int32_t totalW = bars*barW + (bars-1)*gap;
		int32_t baseY = r.y + r.h - X::hidpiSize(8);
		int32_t left = r.x + r.w - X::hidpiSize(8) - totalW;
		for(int32_t i=0; i<bars; i++) {
			int32_t bh = (i+1)*step + 1;
			graph_fill_rect(g, left + i*(barW+gap), baseY-bh, barW, bh,
					(i < level) ? theme->basic.fgColor : theme->basic.fgDisableColor);
		}
	}

protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		/*hairline separating the two panel rows*/
		graph_line(g, r.x+X::hidpiSize(8), r.y, r.x+r.w-X::hidpiSize(8), r.y, 0x33000000);

		drawIcon(g, theme, r);

		std::string text;
		if(!available)
			text = "WiFi unavailable";
		else if(state == "connected")
			text = ssid.empty() ? "WiFi connected" : ssid;
		else if(state == "connecting")
			text = "WiFi connecting...";
		else
			text = "WiFi not connected";

		int32_t tx = r.x + X::hidpiSize(30);
		int32_t tw = r.w - X::hidpiSize(30) - X::hidpiSize(8);
		if(connected()) {
			drawSignal(g, theme, r);
			tw -= X::hidpiSize(24);
		}
		/*long ssids must truncate at the signal icon, not draw over it*/
		graph_set_clip(g, tx, r.y, tw, r.h);
		graph_draw_text_font_align(g, tx, r.y, tw, r.h, text.c_str(),
				theme->getFont(), theme->basic.fontSize, theme->basic.fgColor,
				FONT_ALIGN_LEFT | FONT_ALIGN_V_CENTER);
		graph_set_clip(g, r.x, r.y, r.w, r.h);
	}

	bool onMouse(xevent_t* ev) {
		if(ev->state != MOUSE_STATE_CLICK)
			return false;
		/*open the unified setup app straight on its Wi-Fi pane (arg 0);
		  it takes focus, so the panel closes itself through Popup::onUnfocus*/
		x_exec("/apps/setup/setup 0");
		return true;
	}

public:
	WifiRow(): available(false), rssi(0) {
		setAlpha(true);
	}

	void refresh() {
		char* ret = dev_cmd(WLAN_DEV, "state");
		if(ret == NULL) {
			if(available) {
				available = false;
				update();
			}
			return;
		}

		json_var_t* obj = json_parse_str(ret);
		free(ret);
		if(obj == NULL)
			return;

		std::string st = json_get_str_def(obj, "state", "");
		std::string ss = json_get_str_def(obj, "ssid", "");
		int32_t rs = json_get_int_def(obj, "rssi", 0);
		json_var_unref(obj);

		if(!available || st != state || ss != ssid || rs != rssi) {
			available = true;
			state = st;
			ssid = ss;
			rssi = rs;
			update();
		}
	}
};

}

void QuickPanel::initBrightness() {
	slider->pending = -1;
	int lv = 200; /*fallback knob position when the driver has no level yet*/
	char* ret = dev_cmd(DISP_DEV, "brightness");
	if(ret != NULL) {
		int q;
		if(sscanf(ret, "brightness=%d", &q) == 1)
			lv = q;
		free(ret);
	}
	slider->setLevel(lv);
}

void QuickPanel::applyBrightness() {
	if(slider->pending < 0)
		return;
	char cmd[32];
	/*prefer powerd's screen setting so the level is persisted and survives
	  sleep/reboot; fall back to the raw display driver on boards whose
	  powerd has no screen command*/
	snprintf(cmd, sizeof(cmd), "screen brightness %d", slider->pending);
	char* ret = dev_cmd("/dev/power0", cmd);
	if(ret == NULL || strncmp(ret, "brightness=", 11) != 0) {
		if(ret != NULL)
			free(ret);
		snprintf(cmd, sizeof(cmd), "brightness %d", slider->pending);
		ret = dev_cmd(DISP_DEV, cmd);
	}
	if(ret != NULL)
		free(ret);
	slider->applied = slider->pending;
	slider->pending = -1;
}

void QuickPanel::onBuild() {
	Popup::onBuild();
	/*xlauncher-style body: keep the WM frame (no NO_FRAME) so MisaWM
	  frosts the sheet and cuts the theme's rounded corners; the root
	  is alpha so the client blends over that frost instead of a flat
	  rectangle*/
	root->setAlpha(true);
	root->setType(Container::VERTICAL);

	Blank* gap = new Blank();
	gap->fix(0, X::hidpiSize(PANEL_PAD));
	root->add(gap);

	Container* row1 = new Container();
	row1->setType(Container::HORIZONTAL);
	row1->fix(0, X::hidpiSize(PANEL_ROW_H));
	root->add(row1);

	Blank* lead = new Blank();
	lead->fix(X::hidpiSize(8), 0);
	row1->add(lead);

	SunIcon* sun = new SunIcon();
	sun->fix(X::hidpiSize(20), 0);
	row1->add(sun);

	Blank* sep = new Blank();
	sep->fix(X::hidpiSize(6), 0);
	row1->add(sep);

	slider = new BrightnessSlider();
	row1->add(slider);

	sep = new Blank();
	sep->fix(X::hidpiSize(6), 0);
	row1->add(sep);

	Label* pct = new Label("--");
	pct->fix(X::hidpiSize(40), 0);
	row1->add(pct);
	slider->setPctLabel(pct);

	Blank* tail = new Blank();
	tail->fix(X::hidpiSize(8), 0);
	row1->add(tail);

	wifiRow = new WifiRow();
	wifiRow->fix(0, X::hidpiSize(PANEL_ROW_H));
	root->add(wifiRow);

	gap = new Blank();
	gap->fix(0, X::hidpiSize(PANEL_PAD));
	root->add(gap);
}

void QuickPanel::onShow() {
	WidgetWin::onShow();
	needInit = true;
	wifiRow->refresh();
}

void QuickPanel::onTimer(uint32_t timerFPS, uint32_t timerSteps) {
	if(getCWin() == NULL || getCWin()->xinfo == NULL || !getCWin()->xinfo->visible)
		return;

	/*slider geometry only exists after the first resize; read the
	  current panel level back once each time the panel opens*/
	if(needInit && slider->getRootArea().w > slider->getRootArea().h) {
		initBrightness();
		needInit = false;
	}

	/*drag events come faster than the DCS command path likes; batch
	  them here so at most one write goes out per tick*/
	applyBrightness();

	if((timerSteps % timerFPS) == 0)
		wifiRow->refresh();
}

QuickPanel::QuickPanel() {
	slider = NULL;
	wifiRow = NULL;
	needInit = true;
	build();
	setTimer(4);
}

bool QuickPanel::shown() {
	return getCWin() != NULL && getCWin()->xinfo != NULL && getCWin()->xinfo->visible;
}

void QuickPanel::toggle(Widget* anchor) {
	if(shown()) {
		hide();
		return;
	}

	grect_t r = anchor->getScreenArea();
	int32_t w = X::hidpiSize(PANEL_W);
	int32_t h = X::hidpiSize(PANEL_H);
	int32_t x = r.x + r.w - w;
	if(x < 0)
		x = 0;
	int32_t y = r.y + r.h;

	if(getCWin() == NULL)
		popup(anchor->getWin(), x, y, w, h, "quickpanel",
				XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_BG_EFFECT);
	else {
		moveTo(x, y);
		pop();
	}
}