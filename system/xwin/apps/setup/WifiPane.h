#ifndef SETUP_WIFI_PANE_H
#define SETUP_WIFI_PANE_H

#include "SetupUI.h"
#include <Widget/List.h>
#include <Widget/EditLine.h>
#include <Widget/LabelButton.h>
#include <Widget/Scroller.h>
#include <string>

namespace Ewok {

struct WifiItem {
	std::string ssid;
	std::string bssid;
	std::string auth;
	std::string cipher;
	int32_t rssi;
	int32_t channel;
	bool connected;

	WifiItem(): rssi(0), channel(0), connected(false) {
	}
};

class WifiPane;

class WifiList: public List {
	WifiPane* pane;
	WifiItem items[64];
	uint32_t count;
	std::string emptyText;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r);
	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r);
	void onSelect(int32_t index);
public:
	WifiList(WifiPane* p);
	void setItems(const WifiItem* src, uint32_t num, const std::string& selectedSsid);
	void setEmptyText(const std::string& s);
	const WifiItem* getItem(int32_t index) const;
	uint32_t getCount() const { return count; }
};

/* Wi-Fi page: status card, network list card, password + connect row.
   Talks to wland on /dev/wl0 (json), logic ported from xwifi. */
class WifiPane: public Pane {
	WifiList* list;
	Scroller* scroller;
	EditLine* password;
	LabelButton* connectBtn;
	LabelButton* refreshBtn;

	std::string wlanState;
	std::string wlanSsid;
	std::string wlanMac;
	std::string wlanIp;
	int32_t wlanRssi;
	bool scanReady;
	uint32_t scanWaitTicks;
	WifiItem cache[64];
	uint32_t cacheNum;

	void triggerScan();
	void refreshList();
	void refreshState();
	void updateEmptyHint();
	void connectSelected();
	void manualRefresh();
	std::string queryWlanIp();

	static void connectClick(Widget* wd, xevent_t* evt, void* arg);
	static void refreshClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	WifiPane();
	void activate();
	void poll(uint32_t timerFPS, uint32_t timerSteps);
	Widget* focusWidget() { return password; }
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif