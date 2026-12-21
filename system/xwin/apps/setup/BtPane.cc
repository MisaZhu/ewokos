#include "BtPane.h"
#include <ewoksys/vdevice.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace Ewok {

static const char* BT_DEV = "/dev/bt0";
static const uint32_t MAX_BT_ITEMS = 32;
static const uint32_t SCAN_WAIT_TICKS = 20;

/* ---------------- btd text protocol helpers (from xbt) ---------------- */

static bool parseIntField(const char* line, const char* key, int32_t* out) {
	const char* p = strstr(line, key);
	if(p == NULL)
		return false;
	*out = atoi(p + strlen(key));
	return true;
}

static bool parseHexField(const char* line, const char* key, uint32_t* out) {
	const char* p = strstr(line, key);
	if(p == NULL)
		return false;
	*out = (uint32_t)strtoul(p + strlen(key), NULL, 16);
	return true;
}

static void parseNameField(const char* line, const char* key, char* out, size_t outsz) {
	const char* p;
	size_t i = 0;
	if(outsz == 0)
		return;
	out[0] = 0;
	p = strstr(line, key);
	if(p == NULL)
		return;
	p += strlen(key);
	while(*p != 0 && *p != '\n' && *p != '\r' && i + 1 < outsz)
		out[i++] = *p++;
	out[i] = 0;
	while(i > 0 && (out[i-1] == ' ' || out[i-1] == '\t'))
		out[--i] = 0;
}

static bool parseAddrField(const char* line, char* out, size_t outsz) {
	const char* p = strstr(line, "device ");
	if(p == NULL || outsz < 18)
		return false;
	p += strlen("device ");
	if(strlen(p) < 17)
		return false;
	memcpy(out, p, 17);
	out[17] = 0;
	return out[2] == ':' && out[5] == ':' && out[8] == ':' &&
			out[11] == ':' && out[14] == ':';
}

static uint32_t parseDeviceList(const char* text, BtItem* items, uint32_t max) {
	uint32_t n = 0;
	const char* p = text;
	char line[256];
	while(*p != 0 && n < max) {
		const char* e = strchr(p, '\n');
		size_t len = (e == NULL) ? strlen(p) : (size_t)(e - p);
		if(len >= sizeof(line))
			len = sizeof(line) - 1;
		memcpy(line, p, len);
		line[len] = 0;

		char addr[24];
		if(parseAddrField(line, addr, sizeof(addr))) {
			BtItem it;
			char name[80];
			int32_t v = 0;
			uint32_t hv = 0;
			it.addr = addr;
			if(parseHexField(line, "class=0x", &hv))
				it.cod = hv;
			if(parseIntField(line, "rssi=", &v))
				it.rssi = v;
			if(parseIntField(line, "connected=", &v))
				it.connected = (v != 0);
			if(parseIntField(line, "paired=", &v))
				it.paired = (v != 0);
			parseNameField(line, "name=", name, sizeof(name));
			if(strcmp(name, "-") != 0)
				it.name = name;
			items[n++] = it;
		}
		if(e == NULL)
			break;
		p = e + 1;
	}
	return n;
}

static const char* codTypeName(uint32_t cod) {
	switch((cod >> 8) & 0x1f) {
	case 0x01: return "Computer";
	case 0x02: return "Phone";
	case 0x03: return "Network";
	case 0x04: return "Audio/Video";
	case 0x05: return "Peripheral";
	case 0x06: return "Imaging";
	case 0x07: return "Wearable";
	case 0x08: return "Toy";
	case 0x09: return "Health";
	default:   return "Unknown";
	}
}

/* card geometry shared by layout and paint */
static void btCards(int32_t w, int32_t h,
		grect_t& status, grect_t& listCard, grect_t& ctrl, int32_t& sectionY) {
	int32_t p = X::hidpiSize(20);
	int32_t top = X::hidpiSize(52);
	status.x = p; status.y = top;
	status.w = w - 2*p; status.h = X::hidpiSize(56);
	sectionY = status.y + status.h + X::hidpiSize(14);
	ctrl.h = X::hidpiSize(96);
	ctrl.x = p; ctrl.y = h - p - ctrl.h; ctrl.w = w - 2*p;
	listCard.x = p; listCard.y = sectionY + X::hidpiSize(24);
	listCard.w = w - 2*p;
	listCard.h = ctrl.y - X::hidpiSize(12) - listCard.y;
	if(listCard.h < 0)
		listCard.h = 0;
}

/* ---------------- device list ---------------- */

BtList::BtList(BtPane* p): pane(p), count(0) {
	emptyText = "Searching devices...";
	setItemSize(X::hidpiSize(36));
}

void BtList::drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, cardBG(theme));
	if(count == 0) {
		graph_draw_text_font(g, r.x+X::hidpiSize(8), r.y+X::hidpiSize(8),
				emptyText.c_str(), theme->getFont(),
				theme->basic.fontSize, subText(theme));
	}
}

void BtList::drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
	if(index < 0 || (uint32_t)index >= count)
		return;
	const BtItem& item = items[index];
	uint32_t fg = ink(theme);
	int32_t inset = X::hidpiSize(2);
	if(index == itemSelected) {
		graph_fill_round(g, r.x, r.y+inset, r.w, r.h-2*inset,
				X::hidpiSize(6), theme->basic.selectBGColor);
		fg = theme->basic.selectColor;
	}

	int32_t tx = r.x + X::hidpiSize(8);
	if(item.connected) {
		drawCheckGlyph(g, tx + X::hidpiSize(6), r.y + r.h/2,
				X::hidpiSize(12), fg);
		tx += X::hidpiSize(18);
	}

	uint32_t subFg = (index == itemSelected) ?
			mixColor(fg, theme->basic.selectBGColor, 70) : subText(theme);
	uint32_t small = theme->basic.fontSize - X::hidpiSize(2);
	if(small < 8)
		small = 8;

	/* same view-clip contract as WifiList: intersect the text column with
	   the list's view clip and restore it, never graph_unset_clip, so a
	   partially scrolled item cannot paint outside the list (ghost trails
	   on the card while smooth-scrolling). */
	int32_t rightLimit = r.x + r.w - X::hidpiSize(46);
	grect_t viewClip = g->clip;
	grect_t textClip = {tx, r.y, rightLimit - tx, r.h};
	if(viewClip.w > 0 && viewClip.h > 0)
		grect_insect(&viewClip, &textClip);
	if(textClip.w > 0 && textClip.h > 0) {
		graph_set_clip(g, textClip.x, textClip.y, textClip.w, textClip.h);
		const char* shown = item.name.empty() ? item.addr.c_str() : item.name.c_str();
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(3), shown,
				theme->getFont(), theme->basic.fontSize, fg);
		char sub[128];
		snprintf(sub, sizeof(sub), "%s  ·  %s", item.addr.c_str(), codTypeName(item.cod));
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(3) + theme->basic.fontSize + X::hidpiSize(1),
				sub, theme->getFont(), small, subFg);
	}
	g->clip = viewClip;

	uint32_t dim = (index == itemSelected) ?
			mixColor(fg, theme->basic.selectBGColor, 45) : dimText(theme);
	if(item.paired)
		drawKeyGlyph(g, r.x + r.w - X::hidpiSize(34), r.y + r.h/2,
				X::hidpiSize(13), fg);
	drawSignalBars(g, r.x + r.w - X::hidpiSize(8), r.y + r.h - X::hidpiSize(8),
			rssiBars(item.rssi), fg, dim);
}

void BtList::onSelect(int32_t index) {
	(void)index;
	update();
}

void BtList::setItems(const BtItem* src, uint32_t num, const std::string& selectedAddr) {
	count = num;
	if(count > MAX_BT_ITEMS)
		count = MAX_BT_ITEMS;
	for(uint32_t i=0; i<count; i++)
		items[i] = src[i];

	setItemNum(count);
	if(count == 0) {
		update();
		return;
	}
	int32_t sel = 0;
	for(uint32_t i=0; i<count; i++) {
		if(items[i].addr == selectedAddr) {
			sel = (int32_t)i;
			break;
		}
	}
	select(sel);
	update();
}

void BtList::setEmptyText(const std::string& s) {
	emptyText = s;
	update();
}

const BtItem* BtList::getItem(int32_t index) const {
	if(index < 0 || (uint32_t)index >= count)
		return NULL;
	return &items[index];
}

/* ---------------- pane ---------------- */

BtPane::BtPane(): Pane("Bluetooth") {
	adapterPresent = false;
	powered = false;
	ready = false;
	scanning = false;
	syncing = false;
	pendingType = 0;
	scanWaitTicks = 0;

	list = new BtList(this);
	add(list);
	scroller = new Scroller();
	add(scroller);
	list->setScrollerV(scroller);

	powerSwitch = new SwitchButton();
	powerSwitch->setOnColor(0xff30d158);
	powerSwitch->setSwitchFunc(switched, this);
	add(powerSwitch);

	pinEdit = new EditLine();
	add(pinEdit);
	connectBtn = new PaneButton("Connect");
	connectBtn->setEventFunc(connectClick, this);
	add(connectBtn);
	pairBtn = new PaneButton("Pair");
	pairBtn->setEventFunc(pairClick, this);
	add(pairBtn);
	unpairBtn = new PaneButton("Unpair");
	unpairBtn->setEventFunc(unpairClick, this);
	add(unpairBtn);
	discBtn = new PaneButton("Disconnect");
	discBtn->setEventFunc(discClick, this);
	add(discBtn);
	scanBtn = new PaneButton("Scan");
	scanBtn->setEventFunc(scanClick, this);
	add(scanBtn);
}

void BtPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t status, listCard, ctrl;
	int32_t sectionY;
	btCards(area.w, area.h, status, listCard, ctrl, sectionY);

	int32_t inset = X::hidpiSize(6);
	int32_t sw = X::hidpiSize(8);
	list->setArea(listCard.x + inset, listCard.y + inset,
			listCard.w - 2*inset - sw, listCard.h - 2*inset);
	scroller->setArea(listCard.x + listCard.w - inset - sw, listCard.y + inset,
			sw, listCard.h - 2*inset);

	int32_t sww = X::hidpiSize(44);
	int32_t swh = X::hidpiSize(24);
	powerSwitch->setArea(status.x + status.w - X::hidpiSize(14) - sww,
			status.y + (status.h - swh)/2, sww, swh);

	/* PIN field + hint share the upper row; all five actions sit in one
	   equal-width row along the bottom edge of the card */
	int32_t m = X::hidpiSize(12);
	int32_t bh = X::hidpiSize(32);
	int32_t gap = X::hidpiSize(8);
	int32_t y1 = ctrl.y + m;
	int32_t y2 = y1 + bh + gap;
	int32_t hintw = X::hidpiSize(150);
	WidgetWin* win = getWin();
	if(win != NULL && win->getTheme() != NULL &&
			win->getTheme()->getFont() != NULL) {
		uint32_t hw = 0, hh = 0;
		font_text_size("PIN left blank uses 0000", win->getTheme()->getFont(),
				win->getTheme()->basic.fontSize, &hw, &hh);
		hintw = (int32_t)hw;
	}
	int32_t pinw = ctrl.w - 2*m - hintw - gap;
	if(pinw < X::hidpiSize(40))
		pinw = X::hidpiSize(40);
	pinEdit->setArea(ctrl.x + m, y1, pinw, bh);
	int32_t bw = (ctrl.w - 2*m - 4*gap) / 5;
	if(bw < X::hidpiSize(64))
		bw = X::hidpiSize(64);
	connectBtn->setArea(ctrl.x + m, y2, bw, bh);
	pairBtn->setArea(ctrl.x + m + bw + gap, y2, bw, bh);
	unpairBtn->setArea(ctrl.x + m + 2*(bw + gap), y2, bw, bh);
	discBtn->setArea(ctrl.x + m + 3*(bw + gap), y2, bw, bh);
	scanBtn->setArea(ctrl.x + m + 4*(bw + gap), y2, bw, bh);
}

void BtPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t status, listCard, ctrl;
	int32_t sectionY;
	btCards(r.w, r.h, status, listCard, ctrl, sectionY);
	status.x += r.x; status.y += r.y;
	listCard.x += r.x; listCard.y += r.y;
	ctrl.x += r.x; ctrl.y += r.y;

	drawCard(g, status, theme);
	drawSectionTitle(g, listCard.x + X::hidpiSize(4),
			sectionY + r.y, "DEVICES", theme);
	drawCard(g, listCard, theme);
	drawCard(g, ctrl, theme);

	int32_t bs = X::hidpiSize(30);
	drawIconBadge(g, status.x + X::hidpiSize(12), status.y + (status.h-bs)/2,
			bs, ICON_BT);
	int32_t tx = status.x + X::hidpiSize(12) + bs + X::hidpiSize(10);
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(9), "Bluetooth",
			theme->getFont(), theme->basic.fontSize + X::hidpiSize(2),
			ink(theme));

	char sub[96];
	if(!adapterPresent)
		snprintf(sub, sizeof(sub), "No adapter (/dev/bt0)");
	else if(!powered)
		snprintf(sub, sizeof(sub), "Off");
	else if(pendingType == 1)
		snprintf(sub, sizeof(sub), "Connecting...");
	else if(pendingType == 2)
		snprintf(sub, sizeof(sub), "Pairing...");
	else
		snprintf(sub, sizeof(sub), "On  ·  %u device%s  ·  %s",
				list->getCount(), list->getCount() == 1 ? "" : "s",
				scanning ? "searching" : (ready ? "discoverable" : "init"));
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(31), sub,
			theme->getFont(), theme->basic.fontSize, subText(theme));

	/* power state word just left of the switch */
	const char* pw = powered ? "On" : "Off";
	uint32_t cw = 0, ch = 0;
	font_text_size(pw, theme->getFont(), theme->basic.fontSize, &cw, &ch);
	int32_t sx = status.x + status.w - X::hidpiSize(14) - X::hidpiSize(44);
	graph_draw_text_font(g, sx - X::hidpiSize(10) - (int32_t)cw,
			status.y + (status.h - (int32_t)theme->basic.fontSize)/2,
			pw, theme->getFont(), theme->basic.fontSize,
			powered ? 0xff30d158 : subText(theme));

	/* PIN hint right-aligned on the input row; dropped when the card is
	   too narrow to keep it clear of the PIN field */
	int32_t m = X::hidpiSize(12);
	int32_t bh = X::hidpiSize(32);
	int32_t gap = X::hidpiSize(8);
	int32_t y1 = ctrl.y + m;
	const char* hint = "PIN left blank uses 0000";
	uint32_t hw = 0, hh = 0;
	font_text_size(hint, theme->getFont(), theme->basic.fontSize, &hw, &hh);
	int32_t pinw = ctrl.w - 2*m - (int32_t)hw - gap;
	if(pinw < X::hidpiSize(40))
		pinw = X::hidpiSize(40);
	int32_t hx = ctrl.x + ctrl.w - m - (int32_t)hw;
	/* the unclamped layout leaves exactly one gap between the PIN field
	   and the hint, so the boundary case must draw (>=, not >) */
	if(hx >= ctrl.x + m + pinw + gap)
		graph_draw_text_font(g, hx, y1 + (bh - (int32_t)theme->basic.fontSize)/2,
				hint, theme->getFont(), theme->basic.fontSize, subText(theme));
}

void BtPane::switched(SwitchButton* wd, bool on, void* arg) {
	(void)wd;
	BtPane* p = (BtPane*)arg;
	if(p->syncing)
		return;
	p->sendCmd(on ? "open" : "close");
	p->refreshState();
	if(on)
		p->triggerScan();
	p->refreshList();
}

void BtPane::connectClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((BtPane*)arg)->connectSelected();
}

void BtPane::pairClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((BtPane*)arg)->pairSelected();
}

void BtPane::unpairClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((BtPane*)arg)->unpairSelected();
}

void BtPane::discClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((BtPane*)arg)->disconnectSelected();
}

void BtPane::scanClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((BtPane*)arg)->manualScan();
}

void BtPane::sendCmd(const char* cmd) {
	char* ret = dev_cmd(BT_DEV, cmd);
	if(ret != NULL)
		free(ret);
}

const BtItem* BtPane::selectedItem() {
	return list->getItem(list->getSelected());
}

void BtPane::activate() {
	Pane::activate();
	refreshState();
	refreshList();
	if(powered)
		triggerScan();
}

void BtPane::poll(uint32_t timerFPS, uint32_t timerSteps) {
	if(!active)
		return;
	if(scanWaitTicks > 0) {
		scanWaitTicks--;
		if(scanWaitTicks == 0)
			updateEmptyHint();
	}
	if((timerSteps % 2) == 0)
		refreshState();
	if(timerFPS > 0 && (timerSteps % timerFPS) == 0)
		refreshList();
}

void BtPane::updateEmptyHint() {
	if(list == NULL || list->getCount() > 0)
		return;
	if(!adapterPresent)
		list->setEmptyText("No Bluetooth adapter (/dev/bt0).");
	else if(!powered)
		list->setEmptyText("Bluetooth is off. Turn it on above.");
	else if(scanning || scanWaitTicks > 0)
		list->setEmptyText("Searching devices...");
	else
		list->setEmptyText("No devices found. Click Scan.");
}

void BtPane::triggerScan() {
	if(!powered)
		return;
	sendCmd("scan 10");
	scanning = true;
	scanWaitTicks = SCAN_WAIT_TICKS;
	updateEmptyHint();
}

void BtPane::manualScan() {
	triggerScan();
	refreshList();
	refreshState();
}

void BtPane::connectSelected() {
	const BtItem* item = selectedItem();
	if(item == NULL)
		return;
	char cmd[128];
	sendCmd("stop");
	snprintf(cmd, sizeof(cmd), "connect %s", item->addr.c_str());
	sendCmd(cmd);
	refreshState();
	refreshList();
}

void BtPane::pairSelected() {
	const BtItem* item = selectedItem();
	if(item == NULL)
		return;
	char cmd[160];
	std::string pin = pinEdit->getContent();
	sendCmd("stop");
	if(pin.empty())
		snprintf(cmd, sizeof(cmd), "pair %s", item->addr.c_str());
	else
		snprintf(cmd, sizeof(cmd), "pair %s %s", item->addr.c_str(), pin.c_str());
	sendCmd(cmd);
	refreshState();
	refreshList();
}

void BtPane::unpairSelected() {
	const BtItem* item = selectedItem();
	if(item == NULL)
		return;
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "unpair %s", item->addr.c_str());
	sendCmd(cmd);
	refreshState();
	refreshList();
}

void BtPane::disconnectSelected() {
	const BtItem* item = selectedItem();
	if(item == NULL)
		return;
	char cmd[128];
	snprintf(cmd, sizeof(cmd), "disconnect %s", item->addr.c_str());
	sendCmd(cmd);
	refreshState();
	refreshList();
}

void BtPane::refreshState() {
	char* ret = dev_cmd(BT_DEV, "state");
	int32_t v = 0;
	bool oldPowered = powered;
	int32_t oldPending = pendingType;
	bool oldPresent = adapterPresent;

	if(ret == NULL) {
		adapterPresent = false;
		powered = false;
		ready = false;
		scanning = false;
		pendingType = 0;
	}
	else {
		adapterPresent = true;
		if(parseIntField(ret, "powered=", &v))
			powered = (v != 0);
		if(parseIntField(ret, "ready=", &v))
			ready = (v != 0);
		if(parseIntField(ret, "scanning=", &v))
			scanning = (v != 0);
		if(parseIntField(ret, "pending=", &v))
			pendingType = v;
		free(ret);
	}

	if(powerSwitch->isOn() != powered) {
		syncing = true;
		powerSwitch->setOn(powered);
		syncing = false;
	}
	if(adapterPresent)
		powerSwitch->enable();
	else
		powerSwitch->disable();
	updateEmptyHint();
	if(oldPowered != powered || oldPending != pendingType || oldPresent != adapterPresent)
		update();
}

void BtPane::refreshList() {
	char* ret = dev_cmd(BT_DEV, "devices");
	if(ret == NULL)
		return;
	std::string selAddr;
	const BtItem* curr = selectedItem();
	if(curr != NULL)
		selAddr = curr->addr;

	BtItem parsed[MAX_BT_ITEMS];
	uint32_t n = parseDeviceList(ret, parsed, MAX_BT_ITEMS);
	free(ret);

	uint32_t oldCount = list->getCount();
	list->setItems(parsed, n, selAddr);
	updateEmptyHint();
	if(oldCount != n)
		update();
}

}