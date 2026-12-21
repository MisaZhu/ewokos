#include "WifiPane.h"
#include <ewoksys/vdevice.h>
#include <tinyjson/tinyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

namespace Ewok {

static const char* WLAN_DEV = "/dev/wl0";
static const char* NET_DEV = "/dev/net0";
static const uint32_t MAX_WIFI_ITEMS = 64;
static const uint32_t SCAN_WAIT_TICKS = 12;

static bool macEquals(const std::string& a, const std::string& b) {
	if(a.empty() || b.empty() || a.size() != b.size())
		return false;
	for(size_t i=0; i<a.size(); i++) {
		if(tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
	}
	return true;
}

static bool secured(const WifiItem& it) {
	return !it.auth.empty() && it.auth != "open" && it.auth != "none";
}

/* card geometry shared by layout and paint */
static void wifiCards(int32_t w, int32_t h,
		grect_t& status, grect_t& listCard, grect_t& ctrl, int32_t& sectionY) {
	int32_t p = X::hidpiSize(20);
	int32_t top = X::hidpiSize(52);
	status.x = p; status.y = top;
	status.w = w - 2*p; status.h = X::hidpiSize(56);
	sectionY = status.y + status.h + X::hidpiSize(14);
	ctrl.h = X::hidpiSize(56);
	ctrl.x = p; ctrl.y = h - p - ctrl.h; ctrl.w = w - 2*p;
	listCard.x = p; listCard.y = sectionY + X::hidpiSize(24);
	listCard.w = w - 2*p;
	listCard.h = ctrl.y - X::hidpiSize(12) - listCard.y;
	if(listCard.h < 0)
		listCard.h = 0;
}

/* ---------------- network list ---------------- */

WifiList::WifiList(WifiPane* p): pane(p), count(0) {
	emptyText = "Scanning Wi-Fi...";
	setItemSize(X::hidpiSize(30));
}

void WifiList::drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, cardBG(theme));
	if(count == 0) {
		graph_draw_text_font(g, r.x+X::hidpiSize(8), r.y+X::hidpiSize(8),
				emptyText.c_str(), theme->getFont(),
				theme->basic.fontSize, subText(theme));
	}
}

void WifiList::drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
	if(index < 0 || (uint32_t)index >= count)
		return;
	const WifiItem& item = items[index];
	uint32_t fg = ink(theme);
	int32_t inset = X::hidpiSize(2);
	if(index == itemSelected) {
		graph_fill_round(g, r.x, r.y+inset, r.w, r.h-2*inset,
				X::hidpiSize(6), theme->basic.selectBGColor);
		fg = theme->basic.selectColor;
	}

	int32_t ty = r.y + (r.h - (int32_t)theme->basic.fontSize)/2;
	int32_t tx = r.x + X::hidpiSize(8);
	if(item.connected) {
		drawCheckGlyph(g, tx + X::hidpiSize(6), r.y + r.h/2,
				X::hidpiSize(12), fg);
		tx += X::hidpiSize(18);
	}

	/* clip the ssid so it can never overdraw the lock/bars column.
	   Intersect with the list's view clip and restore it afterwards:
	   graph_unset_clip would drop the view clip too, so an item partially
	   scrolled off the edge would paint its text/lock/bars outside the
	   list and leave ghost trails on the card while smooth-scrolling. */
	int32_t rightLimit = r.x + r.w - X::hidpiSize(46);
	grect_t viewClip = g->clip;
	grect_t textClip = {tx, r.y, rightLimit - tx, r.h};
	if(viewClip.w > 0 && viewClip.h > 0)
		grect_insect(&viewClip, &textClip);
	if(textClip.w > 0 && textClip.h > 0) {
		graph_set_clip(g, textClip.x, textClip.y, textClip.w, textClip.h);
		graph_draw_text_font(g, tx, ty, item.ssid.c_str(),
				theme->getFont(), theme->basic.fontSize, fg);
	}
	g->clip = viewClip;

	uint32_t dim = (index == itemSelected) ?
			mixColor(fg, theme->basic.selectBGColor, 45) : dimText(theme);
	if(secured(item))
		drawLockGlyph(g, r.x + r.w - X::hidpiSize(34), r.y + r.h/2,
				X::hidpiSize(13), fg);
	drawSignalBars(g, r.x + r.w - X::hidpiSize(8), r.y + r.h - X::hidpiSize(7),
			rssiBars(item.rssi), fg, dim);
}

void WifiList::onSelect(int32_t index) {
	(void)index;
	update();
}

void WifiList::setItems(const WifiItem* src, uint32_t num, const std::string& selectedSsid) {
	count = num;
	if(count > MAX_WIFI_ITEMS)
		count = MAX_WIFI_ITEMS;
	for(uint32_t i=0; i<count; i++)
		items[i] = src[i];

	setItemNum(count);
	if(count == 0) {
		update();
		return;
	}
	int32_t sel = 0;
	for(uint32_t i=0; i<count; i++) {
		if(items[i].ssid == selectedSsid) {
			sel = (int32_t)i;
			break;
		}
	}
	select(sel);
	update();
}

void WifiList::setEmptyText(const std::string& s) {
	emptyText = s;
	update();
}

const WifiItem* WifiList::getItem(int32_t index) const {
	if(index < 0 || (uint32_t)index >= count)
		return NULL;
	return &items[index];
}

/* ---------------- pane ---------------- */

WifiPane::WifiPane(): Pane("Wi-Fi") {
	wlanRssi = 0;
	scanReady = false;
	scanWaitTicks = 0;
	cacheNum = 0;

	list = new WifiList(this);
	add(list);
	scroller = new Scroller();
	add(scroller);
	list->setScrollerV(scroller);

	password = new EditLine();
	add(password);
	connectBtn = new PaneButton("Connect");
	connectBtn->setEventFunc(connectClick, this);
	add(connectBtn);
	refreshBtn = new PaneButton("Refresh");
	refreshBtn->setEventFunc(refreshClick, this);
	add(refreshBtn);
}

void WifiPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t status, listCard, ctrl;
	int32_t sectionY;
	wifiCards(area.w, area.h, status, listCard, ctrl, sectionY);

	int32_t inset = X::hidpiSize(6);
	int32_t sw = X::hidpiSize(8);
	list->setArea(listCard.x + inset, listCard.y + inset,
			listCard.w - 2*inset - sw, listCard.h - 2*inset);
	scroller->setArea(listCard.x + listCard.w - inset - sw, listCard.y + inset,
			sw, listCard.h - 2*inset);

	int32_t m = X::hidpiSize(10);
	int32_t bh = X::hidpiSize(32);
	int32_t bw = X::hidpiSize(88);
	int32_t gap = X::hidpiSize(8);
	int32_t by = ctrl.y + (ctrl.h - bh)/2;
	refreshBtn->setArea(ctrl.x + ctrl.w - m - bw, by, bw, bh);
	connectBtn->setArea(ctrl.x + ctrl.w - m - 2*bw - gap, by, bw, bh);
	int32_t px = ctrl.x + m;
	int32_t pw = (ctrl.x + ctrl.w - m - 2*bw - gap) - gap - px;
	if(pw < X::hidpiSize(40))
		pw = X::hidpiSize(40);
	password->setArea(px, by, pw, bh);
}

void WifiPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t status, listCard, ctrl;
	int32_t sectionY;
	wifiCards(r.w, r.h, status, listCard, ctrl, sectionY);
	/* cards are drawn in root coordinates */
	status.x += r.x; status.y += r.y;
	listCard.x += r.x; listCard.y += r.y;
	ctrl.x += r.x; ctrl.y += r.y;

	drawCard(g, status, theme);
	drawSectionTitle(g, listCard.x + X::hidpiSize(4),
			sectionY + r.y, "NETWORKS", theme);
	drawCard(g, listCard, theme);
	drawCard(g, ctrl, theme);

	/* status card: badge + title + connection summary + state chip */
	int32_t bs = X::hidpiSize(30);
	drawIconBadge(g, status.x + X::hidpiSize(12), status.y + (status.h-bs)/2,
			bs, ICON_WIFI);
	int32_t tx = status.x + X::hidpiSize(12) + bs + X::hidpiSize(10);
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(9), "Wi-Fi",
			theme->getFont(), theme->basic.fontSize + X::hidpiSize(2),
			ink(theme));

	const char* chip = "Scanning";
	uint32_t chipColor = subText(theme);
	std::string sub = "Not connected";
	if(wlanState == "connecting") {
		chip = "Connecting";
		chipColor = 0xffff9f0a;
		sub = "Connecting to " + wlanSsid + "...";
	}
	else if(wlanState == "connected" && wlanIp.empty()) {
		chip = "Getting IP";
		chipColor = 0xffff9f0a;
		sub = "Connected to " + wlanSsid + ", getting IP address...";
	}
	else if(wlanState == "connected") {
		chip = "Connected";
		chipColor = 0xff30d158;
		sub = "Connected to " + wlanSsid;
		if(!wlanIp.empty())
			sub += "  ·  " + wlanIp;
	}
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(31), sub.c_str(),
			theme->getFont(), theme->basic.fontSize, subText(theme));

	uint32_t cw = 0, ch = 0;
	font_text_size(chip, theme->getFont(), theme->basic.fontSize, &cw, &ch);
	graph_draw_text_font(g, status.x + status.w - X::hidpiSize(14) - (int32_t)cw,
			status.y + (status.h - (int32_t)theme->basic.fontSize)/2,
			chip, theme->getFont(), theme->basic.fontSize, chipColor);
}

void WifiPane::connectClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((WifiPane*)arg)->connectSelected();
}

void WifiPane::refreshClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((WifiPane*)arg)->manualRefresh();
}

void WifiPane::activate() {
	Pane::activate();
	/* one scan kick on entry; the driver auto-rescans while disconnected.
	   Periodic scan commands pinned wland's worker at 100% CPU (xwifi). */
	triggerScan();
	refreshState();
	refreshList();
}

void WifiPane::poll(uint32_t timerFPS, uint32_t timerSteps) {
	if(!active)
		return;
	if(scanWaitTicks > 0) {
		scanWaitTicks--;
		if(scanWaitTicks == 0)
			updateEmptyHint();
	}
	if((timerSteps % 2) == 0)
		refreshState();
	if(timerFPS > 0 && (timerSteps % (timerFPS*2)) == 0)
		refreshList();
}

void WifiPane::updateEmptyHint() {
	if(list == NULL || list->getCount() > 0)
		return;
	if(scanReady || scanWaitTicks == 0)
		list->setEmptyText("No Wi-Fi found. Click Refresh to rescan.");
	else
		list->setEmptyText("Scanning Wi-Fi...");
}

void WifiPane::triggerScan() {
	char* ret = dev_cmd(WLAN_DEV, "scan");
	scanReady = false;
	scanWaitTicks = SCAN_WAIT_TICKS;
	updateEmptyHint();
	if(ret != NULL)
		free(ret);
}

void WifiPane::manualRefresh() {
	triggerScan();
	refreshState();
	refreshList();
}

void WifiPane::connectSelected() {
	const WifiItem* item = list->getItem(list->getSelected());
	if(item == NULL)
		return;
	char cmd[192];
	snprintf(cmd, sizeof(cmd), "connect %s %s",
			item->ssid.c_str(), password->getContent().c_str());
	char* ret = dev_cmd(WLAN_DEV, cmd);
	if(ret != NULL)
		free(ret);
	refreshState();
	refreshList();
}

void WifiPane::refreshList() {
	char* ret = dev_cmd(WLAN_DEV, "list");
	if(ret == NULL)
		return;
	json_var_t* arr = json_parse_str(ret);
	free(ret);
	if(arr == NULL)
		return;

	std::string selectedSsid;
	const WifiItem* curr = list->getItem(list->getSelected());
	if(curr != NULL)
		selectedSsid = curr->ssid;

	/* dedup by ssid keeping the strongest AP */
	WifiItem incoming[MAX_WIFI_ITEMS];
	uint32_t incomingNum = 0;
	uint32_t num = json_var_array_size(arr);
	for(uint32_t i=0; i<num; i++) {
		json_var_t* item = json_var_array_get_var(arr, i);
		if(item == NULL)
			continue;
		WifiItem wifi;
		wifi.ssid = json_get_str_def(item, "ssid", "");
		wifi.bssid = json_get_str_def(item, "bssid", "");
		wifi.auth = json_get_str_def(item, "auth", "");
		wifi.cipher = json_get_str_def(item, "cipher", "");
		wifi.rssi = json_get_int_def(item, "rssi", 0);
		wifi.channel = json_get_int_def(item, "channel", 0);
		wifi.connected = json_get_bool_def(item, "selected", false);
		if(wifi.ssid.empty())
			continue;

		int32_t existed = -1;
		for(uint32_t j=0; j<incomingNum; j++) {
			if(incoming[j].ssid == wifi.ssid) {
				existed = (int32_t)j;
				break;
			}
		}
		if(existed >= 0) {
			WifiItem& old = incoming[existed];
			bool connected = old.connected || wifi.connected;
			if(wifi.rssi > old.rssi)
				old = wifi;
			old.connected = connected;
		}
		else if(incomingNum < MAX_WIFI_ITEMS) {
			incoming[incomingNum++] = wifi;
		}
	}

	/* merge into cache: the driver's scan cache empties during a connect,
	   so missing entries must survive (xwifi) */
	for(uint32_t i=0; i<incomingNum; i++) {
		int32_t slot = -1;
		for(uint32_t j=0; j<cacheNum; j++) {
			if(cache[j].ssid == incoming[i].ssid) {
				slot = (int32_t)j;
				break;
			}
		}
		if(slot >= 0)
			cache[slot] = incoming[i];
		else if(cacheNum < MAX_WIFI_ITEMS)
			cache[cacheNum++] = incoming[i];
	}
	for(uint32_t j=0; j<cacheNum; j++) {
		cache[j].connected = (!wlanSsid.empty() &&
				cache[j].ssid == wlanSsid &&
				(wlanState == "connected" || wlanState == "connecting"));
	}

	list->setItems(cache, cacheNum, selectedSsid);
	updateEmptyHint();
	json_var_unref(arr);
}

std::string WifiPane::queryWlanIp() {
	if(wlanMac.empty())
		return "";
	char* ret = dev_cmd(NET_DEV, "ip");
	if(ret == NULL)
		return "";
	json_var_t* arr = json_parse_str(ret);
	free(ret);
	if(arr == NULL)
		return "";
	std::string ip;
	uint32_t num = json_var_array_size(arr);
	for(uint32_t i=0; i<num; i++) {
		json_var_t* it = json_var_array_get_var(arr, i);
		if(it == NULL)
			continue;
		if(macEquals(json_get_str_def(it, "mac", ""), wlanMac)) {
			ip = json_get_str_def(it, "ip", "");
			break;
		}
	}
	json_var_unref(arr);
	return ip;
}

void WifiPane::refreshState() {
	char* ret = dev_cmd(WLAN_DEV, "state");
	if(ret == NULL)
		return;
	json_var_t* obj = json_parse_str(ret);
	free(ret);
	if(obj == NULL)
		return;

	std::string oldState = wlanState;
	std::string oldIp = wlanIp;
	wlanState = json_get_str_def(obj, "state", "unknown");
	wlanSsid = json_get_str_def(obj, "ssid", "");
	wlanMac = json_get_str_def(obj, "mac", "");
	wlanRssi = json_get_int_def(obj, "rssi", 0);
	wlanIp = json_get_str_def(obj, "ip", "");
	if(wlanIp.empty())
		wlanIp = queryWlanIp();
	scanReady = json_get_bool_def(obj, "scan_ready", false);
	if(scanReady)
		scanWaitTicks = 0;
	updateEmptyHint();
	json_var_unref(obj);

	if(oldState != wlanState || oldIp != wlanIp)
		update();
}

}