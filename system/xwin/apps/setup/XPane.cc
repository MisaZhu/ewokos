#include "XPane.h"
#include <x/x.h>
#include <x/xtheme.h>
#include <x/xwm.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <dirent.h>
#include <string.h>
#include <stdio.h>
#include <algorithm>

namespace Ewok {

/* card geometry shared by layout and paint */
static void xCards(int32_t w, int32_t h,
		grect_t& theme, grect_t& display, grect_t& render, grect_t& apply,
		int32_t& secY1, int32_t& secY2, int32_t& secY3) {
	int32_t p = X::hidpiSize(20);
	secY1 = X::hidpiSize(52);
	theme.x = p; theme.y = secY1 + X::hidpiSize(18);
	theme.w = w - 2*p; theme.h = 2*X::hidpiSize(30) + X::hidpiSize(8);
	secY2 = theme.y + theme.h + X::hidpiSize(8);
	display.x = p; display.y = secY2 + X::hidpiSize(18);
	display.w = w - 2*p; display.h = 3*X::hidpiSize(30) + X::hidpiSize(8);
	secY3 = display.y + display.h + X::hidpiSize(8);
	render.x = p; render.y = secY3 + X::hidpiSize(18);
	render.w = w - 2*p; render.h = X::hidpiSize(30) + X::hidpiSize(8);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

/* enumerate the x server theme packs (dirs under /usr/x/themes) or the
   installed window managers (binaries under /sbin/x/xwm); a desktop always
   runs one of the installed WMs - no "none" choice. The xwm theme packs
   under /usr/x/xwm follow the WM names and are not listed separately. */
static void listChoices(const char* path, bool wantDirs, const char* prefix,
		std::vector<std::string>& out) {
	out.clear();
	DIR* d = opendir(path);
	if(d == NULL)
		return;
	struct dirent* it;
	while((it = readdir(d)) != NULL) {
		if(it->d_name[0] == '.')
			continue;
		/*deploy backups (<name>.old) are not selectable WMs*/
		size_t n = strlen(it->d_name);
		if(n > 4 && strcmp(it->d_name + n - 4, ".old") == 0)
			continue;
		if(prefix != NULL && strncmp(it->d_name, prefix, strlen(prefix)) != 0)
			continue;
		if(wantDirs && it->d_type != DT_DIR)
			continue;
		if(!wantDirs && it->d_type == DT_DIR)
			continue;
		out.push_back(it->d_name);
	}
	closedir(d);
	std::sort(out.begin(), out.end());
}

XPane::XPane(FileDialog* fild):
		Pane("X Server"), fileDialog(fild), menu(NULL), loaded(false) {
	memset(&conf, 0, sizeof(conf));

	themeBtn = new PaneButton("");
	themeBtn->setEventFunc(themeClick, this);
	add(themeBtn);
	xwmBtn = new PaneButton("");
	xwmBtn->setEventFunc(xwmClick, this);
	add(xwmBtn);

	hidpiSw = new SwitchButton();
	add(hidpiSw);
	scaleSl = new RoundSlider(this);
	scaleSl->setRange(21);      /* scale 1.0..3.0 step 0.1 */
	add(scaleSl);
	logoBtn = new PaneButton("");
	logoBtn->setEventFunc(logoClick, this);
	add(logoBtn);

	fpsSw = new SwitchButton();
	add(fpsSw);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void XPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t theme, display, render, apply;
	int32_t secY1, secY2, secY3;
	xCards(area.w, area.h, theme, display, render, apply, secY1, secY2, secY3);

	int32_t rowH = X::hidpiSize(30);
	int32_t bw = X::hidpiSize(170);
	int32_t sw = X::hidpiSize(44);
	int32_t sh = X::hidpiSize(22);
	int32_t rm = X::hidpiSize(12);

	themeBtn->setArea(theme.x + theme.w - rm - bw,
			theme.y + X::hidpiSize(4), bw, rowH);
	xwmBtn->setArea(theme.x + theme.w - rm - bw,
			theme.y + X::hidpiSize(4) + rowH, bw, rowH);

	hidpiSw->setArea(display.x + display.w - rm - sw,
			display.y + X::hidpiSize(4) + (rowH - sh)/2, sw, sh);
	int32_t slH = X::hidpiSize(16);
	int32_t slX = display.x + X::hidpiSize(130);
	int32_t slW = display.w - X::hidpiSize(130) - X::hidpiSize(56);
	scaleSl->setArea(slX, display.y + X::hidpiSize(4) + rowH + (rowH - slH)/2, slW, slH);
	logoBtn->setArea(display.x + display.w - rm - bw,
			display.y + X::hidpiSize(4) + 2*rowH, bw, rowH);

	fpsSw->setArea(render.x + render.w - rm - sw,
			render.y + X::hidpiSize(4) + (rowH - sh)/2, sw, sh);

	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void XPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t themeC, display, render, apply;
	int32_t secY1, secY2, secY3;
	xCards(r.w, r.h, themeC, display, render, apply, secY1, secY2, secY3);
	themeC.x += r.x; themeC.y += r.y;
	display.x += r.x; display.y += r.y;
	render.x += r.x; render.y += r.y;
	apply.x += r.x; apply.y += r.y;

	drawSectionTitle(g, themeC.x + X::hidpiSize(4), secY1 + r.y, "THEME", theme);
	drawCard(g, themeC, theme);
	drawSectionTitle(g, display.x + X::hidpiSize(4), secY2 + r.y, "DISPLAY", theme);
	drawCard(g, display, theme);
	drawSectionTitle(g, render.x + X::hidpiSize(4), secY3 + r.y, "RENDER", theme);
	drawCard(g, render, theme);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(30);
	int32_t lx = themeC.x + X::hidpiSize(12);
	const char* themeLabels[2] = { "Theme", "Window manager" };
	for(int i=0; i<2; i++) {
		int32_t ry = themeC.y + X::hidpiSize(4) + i*rowH;
		graph_draw_text_font(g, lx, ry + (rowH - fs)/2,
				themeLabels[i], theme->getFont(), fs, ink(theme));
		if(i > 0)
			drawRowSep(g, lx, ry, themeC.w - X::hidpiSize(24), theme);
	}

	lx = display.x + X::hidpiSize(12);
	const char* dispLabels[3] = { "HiDPI", "HiDPI scale", "Logo" };
	for(int i=0; i<3; i++) {
		int32_t ry = display.y + X::hidpiSize(4) + i*rowH;
		graph_draw_text_font(g, lx, ry + (rowH - fs)/2,
				dispLabels[i], theme->getFont(), fs, ink(theme));
		if(i > 0)
			drawRowSep(g, lx, ry, display.w - X::hidpiSize(24), theme);
	}
	char v[16];
	snprintf(v, sizeof(v), "%.1f", 1.0f + scaleSl->getValue()*0.1f);
	graph_draw_text_font(g, display.x + display.w - X::hidpiSize(40),
			display.y + X::hidpiSize(4) + rowH + (rowH - fs)/2,
			v, theme->getFont(), fs, subText(theme));

	graph_draw_text_font(g, render.x + X::hidpiSize(12),
			render.y + X::hidpiSize(4) + (rowH - fs)/2,
			"Async present", theme->getFont(), fs, ink(theme));

	drawApplyHint(g, theme, r, apply,
			"Theme and WM apply now; display and render changes apply after X restarts.");
	/*status sits one line above the hint so neither touches the Apply row*/
	if(!status.empty())
		graph_draw_text_font(g, r.x + pad(),
				apply.y - 2*fs - X::hidpiSize(16), status.c_str(),
				theme->getFont(), fs, subText(theme));
}

void XPane::popupMenu(Widget* anchor, bool themes) {
	if(menu != NULL) {
		delete menu;
		menu = NULL;
	}
	std::vector<std::string>& names = themes ? themeNames : xwmNames;
	listChoices(themes ? X_THEME_ROOT : "/sbin/x/xwm",
			themes, NULL, names);
	if(names.empty())
		return;

	menu = new Menu();
	menu->setItemSize(X::hidpiSize(24));
	for(uint32_t i=0; i<names.size(); i++)
		menu->add(i, names[i], NULL, NULL,
				themes ? themeMenuPick : xwmMenuPick, this);
	grect_t sa = anchor->getScreenArea(false);
	menu->popup(getWin(), sa.x, sa.y + sa.h, X::hidpiSize(200),
			names.size()*menu->getItemSize(), "menu", XWIN_STYLE_NO_TITLE);
	menu->pop();
}

void XPane::themeMenuPick(MenuItem* item, void* arg) {
	XPane* p = (XPane*)arg;
	p->themeBtn->setLabel(item->title);
	p->update();
}

void XPane::xwmMenuPick(MenuItem* item, void* arg) {
	XPane* p = (XPane*)arg;
	p->xwmBtn->setLabel(item->title);
	p->update();
}

void XPane::themeClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((XPane*)arg)->popupMenu(wd, true);
}

void XPane::xwmClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((XPane*)arg)->popupMenu(wd, false);
}

void XPane::logoClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	XPane* p = (XPane*)arg;
	char dir[FS_FULL_NAME_MAX];
	vfs_dir_name(p->logoBtn->getLabel().c_str(), dir, FS_FULL_NAME_MAX);
	p->fileDialog->setInitPath(dir);
	p->fileDialog->popup(wd->getWin(), 320, 320, "image", XWIN_STYLE_NO_RESIZE, wd);
}

void XPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((XPane*)arg)->applyConf();
}

void XPane::activate() {
	Pane::activate();
	loadConf();
}

void XPane::loadConf() {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;
	proto_t out;
	PF->init(&out);
	if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_CONF, NULL, &out) != 0) {
		PF->clear(&out);
		return;
	}
	/*validity marker: an old server's empty reply reads 0 here*/
	if(proto_read_int(&out) != 1) {
		PF->clear(&out);
		return;
	}
	proto_read_to(&out, &conf, sizeof(conf));
	PF->clear(&out);
	loaded = true;

	themeBtn->setLabel(conf.theme);
	/*an unset xwm falls back to the default WM, never to a "none" choice*/
	const char* defwm = strrchr(X_DEFAULT_XWM, '/');
	xwmBtn->setLabel(conf.xwm[0] != 0 ? conf.xwm :
			(defwm != NULL ? defwm+1 : X_DEFAULT_XWM));
	hidpiSw->setOn(conf.hidpi);
	fpsSw->setOn(conf.fps_async);
	float s = conf.hidpi_scale;
	if(s < 1.0f) s = 1.0f;
	if(s > 3.0f) s = 3.0f;
	scaleSl->setValue((uint32_t)((s - 1.0f)*10 + 0.5f));
	logoBtn->setLabel(conf.logo);
	update();
}

void XPane::applyConf() {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;

	x_conf_info_t c;
	memset(&c, 0, sizeof(c));
	strncpy(c.theme, themeBtn->getLabel().c_str(), sizeof(c.theme)-1);
	strncpy(c.xwm, xwmBtn->getLabel().c_str(), sizeof(c.xwm)-1);
	strncpy(c.logo, logoBtn->getLabel().c_str(), sizeof(c.logo)-1);
	c.hidpi = hidpiSw->isOn();
	c.fps_async = fpsSw->isOn();
	c.hidpi_scale = 1.0f + scaleSl->getValue()*0.1f;

	proto_t in, out;
	PF->init(&in)->add(&in, &c, sizeof(c));
	PF->init(&out);
	int res = dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_CONF, &in, &out);
	int rc = -1;
	if(res == 0)
		rc = proto_read_int(&out);
	PF->clear(&in);
	PF->clear(&out);

	if(rc == 0) {
		memcpy(&conf, &c, sizeof(c));
		loaded = true;
		status = "Saved.";
	}
	else {
		status = "Cannot save /etc/x/x.json.";
	}
	update();
}

bool XPane::handleDialog(XWin* from, int res, void* arg) {
	if(from == fileDialog && arg == logoBtn) {
		if(res == Dialog::RES_OK)
			logoBtn->setLabel(fileDialog->getResult());
		return true;
	}
	return false;
}

}