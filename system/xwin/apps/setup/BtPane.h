#ifndef SETUP_BT_PANE_H
#define SETUP_BT_PANE_H

#include "SetupUI.h"
#include <Widget/List.h>
#include <Widget/EditLine.h>
#include <Widget/LabelButton.h>
#include <Widget/Scroller.h>
#include <Widget/SwitchButton.h>
#include <string>

namespace Ewok {

struct BtItem {
	std::string addr;
	std::string name;
	uint32_t cod;
	int32_t rssi;
	bool connected;
	bool paired;

	BtItem(): cod(0), rssi(0), connected(false), paired(false) {
	}
};

class BtPane;

class BtList: public List {
	BtPane* pane;
	BtItem items[32];
	uint32_t count;
	std::string emptyText;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r);
	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r);
	void onSelect(int32_t index);
public:
	BtList(BtPane* p);
	void setItems(const BtItem* src, uint32_t num, const std::string& selectedAddr);
	void setEmptyText(const std::string& s);
	const BtItem* getItem(int32_t index) const;
	uint32_t getCount() const { return count; }
};

/* Bluetooth page: power switch card, device list, pair/connect actions.
   Talks to btd on /dev/bt0 (plain key=value text), logic ported from xbt. */
class BtPane: public Pane {
	BtList* list;
	Scroller* scroller;
	SwitchButton* powerSwitch;
	EditLine* pinEdit;
	LabelButton* connectBtn;
	LabelButton* pairBtn;
	LabelButton* unpairBtn;
	LabelButton* discBtn;
	LabelButton* scanBtn;

	bool adapterPresent;
	bool powered;
	bool ready;
	bool scanning;
	bool syncing;      /* suppress switch callback while mirroring btd state */
	int32_t pendingType;
	uint32_t scanWaitTicks;

	void sendCmd(const char* cmd);
	void triggerScan();
	void manualScan();
	void refreshState();
	void refreshList();
	void updateEmptyHint();
	void connectSelected();
	void pairSelected();
	void unpairSelected();
	void disconnectSelected();
	const BtItem* selectedItem();

	static void switched(SwitchButton* wd, bool on, void* arg);
	static void connectClick(Widget* wd, xevent_t* evt, void* arg);
	static void pairClick(Widget* wd, xevent_t* evt, void* arg);
	static void unpairClick(Widget* wd, xevent_t* evt, void* arg);
	static void discClick(Widget* wd, xevent_t* evt, void* arg);
	static void scanClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	BtPane();
	void activate();
	void poll(uint32_t timerFPS, uint32_t timerSteps);
	Widget* focusWidget() { return pinEdit; }
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif