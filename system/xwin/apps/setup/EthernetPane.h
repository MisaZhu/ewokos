#ifndef SETUP_ETHERNET_PANE_H
#define SETUP_ETHERNET_PANE_H

#include "SetupUI.h"
#include <Widget/EditLine.h>
#include <WidgetEx/ComboBox.h>
#include <string>

namespace Ewok {

/* Ethernet page: link status, IPv4 mode (DHCP / static address) and
   interface details. Mode/address changes are sent to netd (/dev/net1 on
   the Mac mini M4, or /dev/net0 on single-stack boards) and persisted by
   netd; the page polls the live state to stay in sync. */
class EthernetPane: public Pane {
	ComboBox* modeCombo;
	EditLine* ipEdit;
	EditLine* maskEdit;
	EditLine* gwEdit;
	PaneButton* applyBtn;
	bool ethDevPresent;
	bool netdPresent;
	bool ifaceFound;
	bool hasIp;
	bool modeStatic;
	bool userDirty;
	std::string netDev;
	std::string netMode;
	std::string mac;
	std::string ip;
	std::string netmask;
	std::string broadcast;
	std::string gateway;

	void refreshState();
	void syncControls();
	bool desiredMatchesServer();
	void applyConfig();
	void setStatus(const std::string& s);

	static void modePick(ComboBox* box, int32_t index, void* arg);
	static void editFocus(Widget* wd, xevent_t* evt, void* arg);
	static void editInput(Widget* wd, uint32_t input, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	EthernetPane();
	void activate();
	void poll(uint32_t timerFPS, uint32_t timerSteps);
	Widget* focusWidget();
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif
