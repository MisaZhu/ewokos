#include "EthernetPane.h"
#include <Widget/RootWidget.h>
#include <ewoksys/vdevice.h>
#include <tinyjson/tinyjson.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

namespace Ewok {

static const char* ETH_DEV = "/dev/eth0";
/* Mac mini M4 runs Wi-Fi on /dev/net0 and wired Ethernet on a second netd
   instance (/dev/net1); boards with netd bound to eth0 still answer on
   /dev/net0, so fall back to it only when /dev/net1 is absent. */
static const char* ETH_NET_DEV = "/dev/net1";
static const char* NET_FALLBACK_DEV = "/dev/net0";
static const char* HINT_DEFAULT = "Apply saves the Ethernet configuration.";

static bool macEquals(const std::string& a, const std::string& b) {
	if(a.empty() || b.empty() || a.size() != b.size())
		return false;
	for(size_t i=0; i<a.size(); i++) {
		if(tolower((unsigned char)a[i]) != tolower((unsigned char)b[i]))
			return false;
	}
	return true;
}

static bool zeroMac(const std::string& m) {
	if(m.empty())
		return true;
	for(size_t i=0; i<m.size(); i++) {
		if(m[i] != '0' && m[i] != ':')
			return false;
	}
	return true;
}

/* MAC straight from the Ethernet device (netd may not be bound to it) */
static std::string readEthMac() {
	proto_t out;
	PF->init(&out);
	uint8_t m[6] = {0};
	bool ok = dev_cntl(ETH_DEV, 0, NULL, &out) == 0 &&
		proto_read_to(&out, m, sizeof(m)) == (int)sizeof(m);
	PF->clear(&out);
	if(!ok || (m[0] | m[1] | m[2] | m[3] | m[4] | m[5]) == 0)
		return "";
	char buf[32];
	snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
			m[0], m[1], m[2], m[3], m[4], m[5]);
	return buf;
}

/* netd registers the Ethernet iface with the DHCP fallback address before
   a lease arrives; that placeholder is not a usable Ethernet address */
static bool isPlaceholderIp(const std::string& addr, const std::string& mask) {
	if(addr.empty() || addr == "0.0.0.0")
		return true;
	if(addr == "169.254.72.2" && mask == "255.255.0.0")
		return true;
	return false;
}

/* strict dotted-quad parse, returns host-order 32-bit value */
static bool parseIPv4(const std::string& s, uint32_t* out) {
	uint32_t val[4];
	size_t pos = 0;
	for(int i=0; i<4; i++) {
		size_t start = pos;
		uint32_t n = 0;
		while(pos < s.size() && isdigit((unsigned char)s[pos])) {
			n = n*10 + (uint32_t)(s[pos] - '0');
			if(n > 255)
				return false;
			pos++;
		}
		if(pos == start)
			return false;
		val[i] = n;
		if(i < 3) {
			if(pos >= s.size() || s[pos] != '.')
				return false;
			pos++;
		}
	}
	if(pos != s.size())
		return false;
	*out = (val[0] << 24) | (val[1] << 16) | (val[2] << 8) | val[3];
	return true;
}

static bool netmaskContiguous(uint32_t mask) {
	uint32_t inv = ~mask;
	return mask != 0 && (inv & (inv + 1)) == 0;
}

static bool validStaticInput(const std::string& ips, const std::string& masks,
		const std::string& gws) {
	uint32_t ipv = 0, maskv = 0, gwv = 0;
	if(!parseIPv4(ips, &ipv) || !parseIPv4(masks, &maskv))
		return false;
	if(ipv == 0 || !netmaskContiguous(maskv))
		return false;
	if(!gws.empty() && gws != "0.0.0.0") {
		if(!parseIPv4(gws, &gwv))
			return false;
		if((gwv & maskv) != (ipv & maskv))
			return false;
	}
	return true;
}

/* pick the non-loopback iface matching the Ethernet MAC; when the driver
   MAC is unavailable, accept the sole non-loopback iface of a present
   Ethernet device */
static bool queryNetDev(const char* dev, const std::string& ethMac,
		bool ethDevPresent, bool& reachable,
		std::string& outIp, std::string& outMask,
		std::string& outBcast, std::string& outGw, std::string& outMac,
		std::string& outMode) {
	reachable = false;
	outIp.clear(); outMask.clear(); outBcast.clear();
	outGw.clear(); outMac.clear(); outMode.clear();

	char* ret = dev_cmd(dev, "ip");
	if(ret == NULL)
		return false;
	reachable = true;
	json_var_t* arr = json_parse_str(ret);
	free(ret);
	if(arr == NULL)
		return false;

	bool found = false;
	std::string fbIp, fbMask, fbBcast, fbGw, fbMac, fbMode;
	bool haveFallback = false;
	uint32_t n = json_var_array_size(arr);
	for(uint32_t i=0; i<n && !found; i++) {
		json_var_t* it = json_var_array_get_var(arr, i);
		if(it == NULL)
			continue;
		std::string eIp = json_get_str_def(it, "ip", "");
		std::string eMask = json_get_str_def(it, "netmask", "");
		std::string eBcast = json_get_str_def(it, "broadcast", "");
		std::string eGw = json_get_str_def(it, "gateway", "");
		std::string eMac = json_get_str_def(it, "mac", "");
		std::string eMode = json_get_str_def(it, "mode", "dhcp");
		if(eIp == "127.0.0.1" || zeroMac(eMac))
			continue;
		if(!ethMac.empty() && macEquals(eMac, ethMac)) {
			outIp = eIp; outMask = eMask; outBcast = eBcast;
			outGw = eGw; outMac = eMac; outMode = eMode;
			found = true;
			break;
		}
		if(!haveFallback) {
			fbIp = eIp; fbMask = eMask; fbBcast = eBcast;
			fbGw = eGw; fbMac = eMac; fbMode = eMode;
			haveFallback = true;
		}
	}
	if(!found && ethDevPresent && ethMac.empty() && haveFallback) {
		outIp = fbIp; outMask = fbMask; outBcast = fbBcast;
		outGw = fbGw; outMac = fbMac; outMode = fbMode;
		found = true;
	}
	json_var_unref(arr);
	return found;
}

/* card geometry shared by layout and paint */
static void ethCards(int32_t w, int32_t h,
		grect_t& status, grect_t& ipv4, grect_t& details, grect_t& apply,
		int32_t& secY1, int32_t& secY2) {
	int32_t p = X::hidpiSize(20);
	int32_t top = X::hidpiSize(52);
	status.x = p; status.y = top;
	status.w = w - 2*p; status.h = X::hidpiSize(56);
	secY1 = status.y + status.h + X::hidpiSize(14);
	ipv4.x = p; ipv4.y = secY1 + X::hidpiSize(18);
	ipv4.w = w - 2*p;
	ipv4.h = 4*X::hidpiSize(36) + X::hidpiSize(8);
	secY2 = ipv4.y + ipv4.h + X::hidpiSize(14);
	details.x = p; details.y = secY2 + X::hidpiSize(18);
	details.w = w - 2*p;
	details.h = 2*X::hidpiSize(30) + X::hidpiSize(8);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

EthernetPane::EthernetPane(): Pane("Ethernet"),
		ethDevPresent(false), netdPresent(false),
		ifaceFound(false), hasIp(false),
		modeStatic(false), userDirty(false) {
	hint = HINT_DEFAULT;

	modeCombo = new ComboBox();
	modeCombo->addItem("DHCP");
	modeCombo->addItem("Static");
	modeCombo->setSelected(0);
	modeCombo->setSelectFunc(modePick, this);
	add(modeCombo);

	ipEdit = new EditLine();
	ipEdit->setEventFunc(editFocus, this);
	ipEdit->setOnInputFunc(editInput, this);
	add(ipEdit);
	maskEdit = new EditLine();
	maskEdit->setEventFunc(editFocus, this);
	maskEdit->setOnInputFunc(editInput, this);
	add(maskEdit);
	gwEdit = new EditLine();
	gwEdit->setEventFunc(editFocus, this);
	gwEdit->setOnInputFunc(editInput, this);
	add(gwEdit);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void EthernetPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t status, ipv4, details, apply;
	int32_t secY1, secY2;
	ethCards(area.w, area.h, status, ipv4, details, apply, secY1, secY2);
	contentH = details.y + details.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(36);
	int32_t ctlH = X::hidpiSize(30);
	int32_t cw = X::hidpiSize(190);
	if(cw > ipv4.w - X::hidpiSize(150))
		cw = ipv4.w - X::hidpiSize(150);
	if(cw < X::hidpiSize(100))
		cw = X::hidpiSize(100);
	int32_t cx = ipv4.x + ipv4.w - X::hidpiSize(12) - cw;
	int32_t comboW = X::hidpiSize(150);
	if(comboW > cw)
		comboW = cw;
	int32_t comboX = ipv4.x + ipv4.w - X::hidpiSize(12) - comboW;
	placeChild(modeCombo, comboX,
			ipv4.y + X::hidpiSize(4) + (rowH - ctlH)/2, comboW, ctlH);

	EditLine* edits[3] = { ipEdit, maskEdit, gwEdit };
	for(int i=0; i<3; i++) {
		if(modeStatic) {
			placeChild(edits[i], cx,
					ipv4.y + X::hidpiSize(4) + (i+1)*rowH +
							(rowH - ctlH)/2, cw, ctlH);
		}
		else
			edits[i]->hide();
	}
	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void EthernetPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t status, ipv4, details, apply;
	int32_t secY1, secY2;
	ethCards(r.w, r.h, status, ipv4, details, apply, secY1, secY2);
	status.x += r.x; status.y += r.y;
	ipv4.x += r.x; ipv4.y += r.y - scrollY;
	details.x += r.x; details.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, ipv4.x + X::hidpiSize(4), secY1 + r.y, "IPV4", theme);
	drawCard(g, status, theme);
	drawCard(g, ipv4, theme);
	drawSectionTitle(g, details.x + X::hidpiSize(4), secY2 + r.y,
			"DETAILS", theme);
	drawCard(g, details, theme);

	int32_t bs = X::hidpiSize(30);
	drawIconBadge(g, status.x + X::hidpiSize(12), status.y + (status.h-bs)/2,
			bs, ICON_ETHERNET);
	int32_t tx = status.x + X::hidpiSize(12) + bs + X::hidpiSize(10);
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(9), "Ethernet",
			theme->getFont(), theme->basic.fontSize + X::hidpiSize(2),
			ink(theme));

	const char* chip = "No Device";
	uint32_t chipColor = subText(theme);
	std::string sub = "No Ethernet interface (/dev/eth0)";
	if(ethDevPresent && !netdPresent) {
		chip = "No Stack";
		sub = "/dev/net0 network stack unavailable";
	}
	else if(ethDevPresent && netdPresent && !ifaceFound) {
		chip = "Disconnected";
		sub = "Ethernet  ·  not managed by netd";
	}
	else if(ethDevPresent && ifaceFound && !hasIp) {
		chip = "No IP";
		chipColor = 0xffff9f0a;
		sub = "Ethernet  ·  waiting for DHCP address";
	}
	else if(ethDevPresent && ifaceFound) {
		chip = "Connected";
		chipColor = 0xff30d158;
		sub = "Ethernet  ·  " + ip;
	}
	graph_draw_text_font(g, tx, status.y + X::hidpiSize(31), sub.c_str(),
			theme->getFont(), theme->basic.fontSize, subText(theme));

	uint32_t cw = 0, ch = 0;
	font_text_size(chip, theme->getFont(), theme->basic.fontSize, &cw, &ch);
	graph_draw_text_font(g, status.x + status.w - X::hidpiSize(14) - (int32_t)cw,
			status.y + (status.h - (int32_t)theme->basic.fontSize)/2,
			chip, theme->getFont(), theme->basic.fontSize, chipColor);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(36);
	int32_t lx = ipv4.x + X::hidpiSize(12);
	const char* ipLabels[4] = {
		"Configure IPv4", "IP Address", "Subnet Mask", "Router"
	};
	std::string ipVals[4];
	ipVals[0] = modeStatic ? "Static" : "DHCP";
	ipVals[1] = (hasIp && !ip.empty()) ? ip : "-";
	ipVals[2] = (hasIp && !netmask.empty()) ? netmask : "-";
	ipVals[3] = (hasIp && !gateway.empty() && gateway != "0.0.0.0") ?
			gateway : "-";
	for(int i=0; i<4; i++) {
		int32_t ry = ipv4.y + X::hidpiSize(4) + i*rowH;
		if(i > 0)
			drawRowSep(g, lx, ry, ipv4.w - X::hidpiSize(24), theme);
		graph_draw_text_font(g, lx, ry + (rowH - fs)/2, ipLabels[i],
				theme->getFont(), fs, ink(theme));
		if(i > 0 && !modeStatic) {
			uint32_t vw = 0, vh = 0;
			font_text_size(ipVals[i].c_str(), theme->getFont(), fs, &vw, &vh);
			graph_draw_text_font(g,
					ipv4.x + ipv4.w - X::hidpiSize(12) - (int32_t)vw,
					ry + (rowH - fs)/2, ipVals[i].c_str(),
					theme->getFont(), fs,
					ipVals[i] == "-" ? dimText(theme) : subText(theme));
		}
	}

	int32_t drowH = X::hidpiSize(30);
	int32_t dlx = details.x + X::hidpiSize(12);
	const char* detLabels[2] = { "Interface", "MAC Address" };
	std::string detVals[2];
	detVals[0] = ethDevPresent ? "eth0" : "-";
	detVals[1] = mac.empty() ? "-" : mac;
	for(int i=0; i<2; i++) {
		int32_t ry = details.y + X::hidpiSize(4) + i*drowH;
		if(i > 0)
			drawRowSep(g, dlx, ry, details.w - X::hidpiSize(24), theme);
		graph_draw_text_font(g, dlx, ry + (drowH - fs)/2, detLabels[i],
				theme->getFont(), fs, ink(theme));
		uint32_t vw = 0, vh = 0;
		font_text_size(detVals[i].c_str(), theme->getFont(), fs, &vw, &vh);
		graph_draw_text_font(g,
				details.x + details.w - X::hidpiSize(12) - (int32_t)vw,
				ry + (drowH - fs)/2, detVals[i].c_str(),
				theme->getFont(), fs,
				detVals[i] == "-" ? dimText(theme) : subText(theme));
	}
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);
}

void EthernetPane::modePick(ComboBox* box, int32_t index, void* arg) {
	(void)box;
	EthernetPane* p = (EthernetPane*)arg;
	p->modeStatic = (index == 1);
	p->userDirty = true;
	p->hint = HINT_DEFAULT;
	p->layout();
	if(p->modeStatic) {
		p->scrollTo(0);
		RootWidget* root = p->getRoot();
		if(root != NULL)
			root->focus(p->ipEdit);
	}
	p->update();
}

/* EditLine does not claim keyboard focus on its own; without this a click
 * leaves focus on the mode ComboBox and typed characters never reach the
 * field. */
void EthernetPane::editFocus(Widget* wd, xevent_t* evt, void* arg) {
	(void)arg;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_DOWN)
		return;
	RootWidget* root = wd->getRoot();
	if(root != NULL)
		root->focus(wd);
}

void EthernetPane::editInput(Widget* wd, uint32_t input, void* arg) {
	(void)wd;
	(void)input;
	EthernetPane* p = (EthernetPane*)arg;
	p->userDirty = true;
}

void EthernetPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((EthernetPane*)arg)->applyConfig();
}

void EthernetPane::setStatus(const std::string& s) {
	hint = s;
	layout();
	update();
}

/* compare a UI text field against the server's canonical dotted-quad */
static bool sameIpText(const std::string& a, const std::string& b) {
	bool aEmpty = a.empty() || a == "0.0.0.0";
	bool bEmpty = b.empty() || b == "0.0.0.0";
	if(aEmpty || bEmpty)
		return aEmpty && bEmpty;
	uint32_t av = 0, bv = 0;
	return parseIPv4(a, &av) && parseIPv4(b, &bv) && av == bv;
}

bool EthernetPane::desiredMatchesServer() {
	if(netDev.empty() || !ifaceFound)
		return false;
	bool wantStatic = (modeCombo->getSelected() == 1);
	if(!wantStatic)
		return netMode == "dhcp";
	if(netMode != "static")
		return false;
	return sameIpText(ipEdit->getContent(), ip) &&
			sameIpText(maskEdit->getContent(), netmask) &&
			sameIpText(gwEdit->getContent(), gateway);
}

void EthernetPane::syncControls() {
	bool wantStatic = (netMode == "static");
	int sel = wantStatic ? 1 : 0;
	if(modeCombo->getSelected() != sel)
		modeCombo->setSelected(sel);
	bool modeChanged = (modeStatic != wantStatic);
	modeStatic = wantStatic;

	std::string vip, vmask, vgw;
	if(hasIp) {
		vip = ip;
		vmask = netmask;
		vgw = (gateway == "0.0.0.0") ? "" : gateway;
	}
	if(ipEdit->getContent() != vip)
		ipEdit->setContent(vip);
	if(maskEdit->getContent() != vmask)
		maskEdit->setContent(vmask);
	if(gwEdit->getContent() != vgw)
		gwEdit->setContent(vgw);
	if(modeChanged)
		layout();
	update();
}

void EthernetPane::activate() {
	hint = HINT_DEFAULT;
	userDirty = false;
	Pane::activate();
	refreshState();
	if(!userDirty)
		syncControls();
}

void EthernetPane::poll(uint32_t timerFPS, uint32_t timerSteps) {
	(void)timerFPS;
	if(!active)
		return;
	if((timerSteps % 2) == 0)
		refreshState();
}

Widget* EthernetPane::focusWidget() {
	return modeStatic ? (Widget*)ipEdit : (Widget*)modeCombo;
}

void EthernetPane::applyConfig() {
	if(netDev.empty()) {
		setStatus("No Ethernet interface.");
		return;
	}
	bool wantStatic = (modeCombo->getSelected() == 1);
	char cmd[192];
	if(wantStatic) {
		std::string ips = ipEdit->getContent();
		std::string masks = maskEdit->getContent();
		std::string gws = gwEdit->getContent();
		if(!validStaticInput(ips, masks, gws)) {
			setStatus("Invalid IP, netmask or router.");
			return;
		}
		if(gws.empty())
			gws = "0.0.0.0";
		snprintf(cmd, sizeof(cmd), "set static %s %s %s",
				ips.c_str(), masks.c_str(), gws.c_str());
	}
	else
		snprintf(cmd, sizeof(cmd), "set dhcp");

	char* ret = dev_cmd(netDev.c_str(), cmd);
	if(ret == NULL) {
		setStatus("Cannot reach network stack.");
		return;
	}
	bool ok = strncmp(ret, "ok", 2) == 0;
	free(ret);
	if(!ok) {
		setStatus("Network stack rejected the settings.");
		return;
	}
	userDirty = true;
	setStatus("Applying...");
}

void EthernetPane::refreshState() {
	bool oldDev = ethDevPresent;
	bool oldNetd = netdPresent;
	bool oldFound = ifaceFound;
	bool oldHasIp = hasIp;
	std::string oldNetDev = netDev;
	std::string oldNetMode = netMode;
	std::string oldMac = mac;
	std::string oldIp = ip;
	std::string oldMask = netmask;
	std::string oldGw = gateway;

	ethDevPresent = dev_get_pid(ETH_DEV) >= 0;
	netdPresent = false;
	ifaceFound = false;
	hasIp = false;
	netDev.clear();
	netMode.clear();

	std::string ethMac = ethDevPresent ? readEthMac() : "";
	std::string fIp, fMask, fBcast, fGw, fMac, fMode;
	bool reachable = false;
	bool found = queryNetDev(ETH_NET_DEV, ethMac, ethDevPresent, reachable,
			fIp, fMask, fBcast, fGw, fMac, fMode);
	const char* usedDev = ETH_NET_DEV;
	if(reachable)
		netdPresent = true;
	else {
		found = queryNetDev(NET_FALLBACK_DEV, ethMac, ethDevPresent, reachable,
				fIp, fMask, fBcast, fGw, fMac, fMode);
		usedDev = NET_FALLBACK_DEV;
		if(reachable)
			netdPresent = true;
	}
	if(found) {
		ifaceFound = true;
		netDev = usedDev;
		netMode = fMode.empty() ? "dhcp" : fMode;
		mac = ethMac.empty() ? fMac : ethMac;
		ip = fIp;
		netmask = fMask;
		broadcast = fBcast;
		gateway = fGw;
		hasIp = !isPlaceholderIp(ip, netmask);
	}
	if(!ifaceFound) {
		mac = ethMac;
		ip.clear();
		netmask.clear();
		broadcast.clear();
		gateway.clear();
	}

	if(ifaceFound)
		applyBtn->enable();
	else
		applyBtn->disable();

	bool changed = oldDev != ethDevPresent || oldNetd != netdPresent ||
			oldFound != ifaceFound || oldHasIp != hasIp ||
			oldNetDev != netDev || oldNetMode != netMode ||
			oldMac != mac || oldIp != ip || oldMask != netmask ||
			oldGw != gateway;
	if(changed)
		update();

	if(userDirty) {
		if(desiredMatchesServer()) {
			userDirty = false;
			syncControls();
			setStatus("Saved.");
		}
	}
	else if(changed || modeCombo->getSelected() !=
			(netMode == "static" ? 1 : 0))
		syncControls();
}

}
