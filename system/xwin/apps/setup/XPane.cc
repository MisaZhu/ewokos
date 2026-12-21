#include "XPane.h"
#include <ewoksys/vfs.h>
#include <string.h>
#include <stdio.h>

namespace Ewok {

/* card geometry shared by layout and paint */
static void xCards(int32_t w, int32_t h,
		grect_t& display, grect_t& render, grect_t& apply,
		int32_t& secY1, int32_t& secY2) {
	int32_t p = X::hidpiSize(20);
	secY1 = X::hidpiSize(52);
	display.x = p; display.y = secY1 + X::hidpiSize(18);
	display.w = w - 2*p; display.h = 3*X::hidpiSize(30) + X::hidpiSize(8);
	secY2 = display.y + display.h + X::hidpiSize(8);
	render.x = p; render.y = secY2 + X::hidpiSize(18);
	render.w = w - 2*p; render.h = X::hidpiSize(30) + X::hidpiSize(8);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

XPane::XPane(FileDialog* fild):
		Pane("X Server"), fileDialog(fild), loaded(false) {
	memset(&conf, 0, sizeof(conf));
	hint = "Display and render changes apply after X restarts.";

	hidpiSw = new SwitchButton();
	add(hidpiSw);
	scaleSl = new RoundSlider(this);
	scaleSl->setRange(21);      /* scale 1.0..3.0 step 0.1 */
	add(scaleSl);
	logoBtn = new PaneButton("");
	logoBtn->setTailToFit(true);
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
	grect_t display, render, apply;
	int32_t secY1, secY2;
	xCards(area.w, area.h, display, render, apply, secY1, secY2);
	contentH = render.y + render.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(30);
	int32_t sw = X::hidpiSize(44);
	int32_t sh = X::hidpiSize(22);
	int32_t rm = X::hidpiSize(12);

	placeChild(hidpiSw, display.x + display.w - rm - sw,
			display.y + X::hidpiSize(4) + (rowH - sh)/2, sw, sh);
	int32_t slH = X::hidpiSize(16);
	int32_t slX = display.x + X::hidpiSize(130);
	int32_t slW = display.w - X::hidpiSize(130) - X::hidpiSize(56);
	placeChild(scaleSl, slX, display.y + X::hidpiSize(4) + rowH + (rowH - slH)/2, slW, slH);
	/*the logo path can be long: stretch the button from just after the
	  row label to the card's right edge*/
	int32_t logoX = display.x + X::hidpiSize(110);
	WidgetWin* win = getWin();
	if(win != NULL) {
		XTheme* theme = win->getTheme();
		uint32_t tw, th;
		font_text_size("Logo", theme->getFont(), theme->basic.fontSize, &tw, &th);
		logoX = display.x + X::hidpiSize(12) + (int32_t)tw + X::hidpiSize(12);
	}
	int32_t logoRight = display.x + display.w - rm;
	if(logoRight - logoX < X::hidpiSize(80))
		logoX = logoRight - X::hidpiSize(80);
	placeChild(logoBtn, logoX, display.y + X::hidpiSize(4) + 2*rowH,
			logoRight - logoX, rowH);

	placeChild(fpsSw, render.x + render.w - rm - sw,
			render.y + X::hidpiSize(4) + (rowH - sh)/2, sw, sh);

	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void XPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t display, render, apply;
	int32_t secY1, secY2;
	xCards(r.w, r.h, display, render, apply, secY1, secY2);
	display.x += r.x; display.y += r.y - scrollY;
	render.x += r.x; render.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, display.x + X::hidpiSize(4), secY1 + r.y, "DISPLAY", theme);
	drawCard(g, display, theme);
	drawSectionTitle(g, render.x + X::hidpiSize(4), secY2 + r.y, "RENDER", theme);
	drawCard(g, render, theme);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(30);
	int32_t lx = display.x + X::hidpiSize(12);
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
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	/*the save status replaces the hint on the same pinned band, so it
	  never lands inside the scrolling view; a longer status wraps and
	  grows the band, hence relayout*/
	if(!status.empty() && hint != status) {
		hint = status;
		layout();
	}
	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);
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
	if(!setupLoadConf(&conf))
		return;
	loaded = true;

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
	/*start from the live conf so the theme/xwm keys owned by the
	  Appearance and Window Manager pages are preserved untouched*/
	x_conf_info_t c;
	if(!setupLoadConf(&c))
		return;
	strncpy(c.logo, logoBtn->getLabel().c_str(), sizeof(c.logo)-1);
	c.hidpi = hidpiSw->isOn();
	c.fps_async = fpsSw->isOn();
	c.hidpi_scale = 1.0f + scaleSl->getValue()*0.1f;

	if(setupSaveConf(&c) == 0) {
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