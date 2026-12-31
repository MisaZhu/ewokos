#include "WmPane.h"
#include "SetupStore.h"
#include <x/x.h>
#include <x/xwm.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/fsinfo.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>

namespace Ewok {

/*runtime xwm theme metrics are device pixels (the theme loader hidpi-scales
  every one of them); the sliders work in logical pixels like the theme
  files, so convert on the way in and scale back on Apply*/
static uint32_t logicalPx(uint32_t v) {
	float ratio = x_hidpi_ratio();
	if(ratio > 1.0f)
		return (uint32_t)(v / ratio + 0.5f);
	return v;
}

/* card geometry shared by layout and paint */
static void wmCards(int32_t w, int32_t h,
		grect_t& pick, grect_t& desk, grect_t& frame, grect_t& effects,
		grect_t& apply,
		int32_t& secY1, int32_t& secY2, int32_t& secY3, int32_t& secY4) {
	int32_t p = X::hidpiSize(20);
	secY1 = X::hidpiSize(52);
	pick.x = p; pick.y = secY1 + X::hidpiSize(18);
	pick.w = w - 2*p; pick.h = X::hidpiSize(36) + X::hidpiSize(8);
	secY2 = pick.y + pick.h + X::hidpiSize(8);
	desk.x = p; desk.y = secY2 + X::hidpiSize(18);
	desk.w = w - 2*p; desk.h = X::hidpiSize(166); /*8 + 112 preview + 8 + 30 row + 8*/
	secY3 = desk.y + desk.h + X::hidpiSize(8);
	frame.x = p; frame.y = secY3 + X::hidpiSize(18);
	frame.w = w - 2*p; frame.h = 3*X::hidpiSize(30) + X::hidpiSize(8);
	secY4 = frame.y + frame.h + X::hidpiSize(8);
	effects.x = p; effects.y = secY4 + X::hidpiSize(18);
	effects.w = w - 2*p; effects.h = 4*X::hidpiSize(28) + X::hidpiSize(8);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

WmPane::WmPane(ColorDialog* cd, FontDialog* fd, FileDialog* fild):
		Pane("Window Manager"), colorDialog(cd), fontDialog(fd),
		fileDialog(fild), loaded(false) {
	memset(&themeCopy, 0, sizeof(themeCopy));
	hint = "Apply saves the theme and pushes it to the window manager.";

	wmCombo = new ComboBox();
	wmCombo->setSelectFunc(wmPick, this);
	add(wmCombo);

	preview = new WallPreview();
	add(preview);

	wallBtn = new PaneButton("");
	wallBtn->setTailToFit(true);
	wallBtn->setEventFunc(wallClick, this);
	add(wallBtn);

	desktopSw = new ColorSwatch();
	desktopSw->setEventFunc(swatchClick, this);
	add(desktopSw);
	frameBgSw = new ColorSwatch();
	frameBgSw->setEventFunc(swatchClick, this);
	add(frameBgSw);
	frameFgSw = new ColorSwatch();
	frameFgSw->setEventFunc(swatchClick, this);
	add(frameFgSw);

	fontBtn = new PaneButton("system");
	fontBtn->setEventFunc(fontClick, this);
	add(fontBtn);

	roundSl = new RoundSlider(this);
	roundSl->setRange(25);      /* corner radius 0..24 */
	add(roundSl);
	titleSl = new RoundSlider(this);
	titleSl->setRange(33);      /* title height 16..48 */
	add(titleSl);
	frameSl = new RoundSlider(this);
	frameSl->setRange(17);      /* frame width 0..16 logical px */
	add(frameSl);
	shadowSl = new RoundSlider(this);
	shadowSl->setRange(33);     /* shadow 0..32 */
	add(shadowSl);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void WmPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t pick, desk, frame, effects, apply;
	int32_t secY1, secY2, secY3, secY4;
	wmCards(area.w, area.h, pick, desk, frame, effects, apply,
			secY1, secY2, secY3, secY4);
	contentH = effects.y + effects.h + pad() - viewTop();
	clampScroll();

	int32_t bw = X::hidpiSize(170);
	int32_t bh = X::hidpiSize(30);
	int32_t pickRowH = X::hidpiSize(36);
	/*narrow card: shrink the selector so it never covers the row label*/
	WidgetWin* win0 = getWin();
	if(win0 != NULL) {
		XTheme* th0 = win0->getTheme();
		uint32_t tw, th;
		font_text_size("Window manager", th0->getFont(), th0->basic.fontSize, &tw, &th);
		int32_t maxBw = pick.w - X::hidpiSize(36) - (int32_t)tw;
		if(maxBw < X::hidpiSize(80))
			maxBw = X::hidpiSize(80);
		if(bw > maxBw)
			bw = maxBw;
	}
	placeChild(wmCombo, pick.x + pick.w - X::hidpiSize(12) - bw,
			pick.y + X::hidpiSize(4) + (pickRowH - bh)/2, bw, bh);

	int32_t m = X::hidpiSize(8);
	placeChild(preview, desk.x + m, desk.y + m,
			desk.w - 2*m, X::hidpiSize(112));

	int32_t rowY = desk.y + m + X::hidpiSize(112) + m;
	int32_t rowH = X::hidpiSize(30);
	int32_t sw = X::hidpiSize(44);
	int32_t sh = X::hidpiSize(22);
	/*the wallpaper path can be long: stretch the button from just after
	  the row label all the way to the color chip*/
	int32_t wallX = desk.x + X::hidpiSize(110);
	WidgetWin* win = getWin();
	if(win != NULL) {
		XTheme* theme = win->getTheme();
		uint32_t tw, th;
		font_text_size("Wallpaper", theme->getFont(), theme->basic.fontSize, &tw, &th);
		wallX = desk.x + X::hidpiSize(12) + (int32_t)tw + X::hidpiSize(12);
	}
	int32_t wallRight = desk.x + desk.w - X::hidpiSize(12) - sw - X::hidpiSize(8);
	if(wallRight - wallX < X::hidpiSize(80))
		wallX = wallRight - X::hidpiSize(80);
	placeChild(desktopSw, desk.x + desk.w - X::hidpiSize(12) - sw,
			rowY + (rowH - sh)/2, sw, sh);
	placeChild(wallBtn, wallX, rowY, wallRight - wallX, rowH);

	int32_t frH = X::hidpiSize(30);
	for(int i=0; i<2; i++) {
		int32_t ry = frame.y + X::hidpiSize(4) + i*frH;
		ColorSwatch* s = (i == 0) ? frameBgSw : frameFgSw;
		placeChild(s, frame.x + frame.w - X::hidpiSize(12) - sw,
				ry + (frH - sh)/2, sw, sh);
	}
	int32_t ry = frame.y + X::hidpiSize(4) + 2*frH;
	placeChild(fontBtn, frame.x + frame.w - X::hidpiSize(12) - bw,
			ry + (frH - rowH)/2, bw, rowH);

	int32_t erH = X::hidpiSize(28);
	int32_t slH = X::hidpiSize(16);
	int32_t slX = effects.x + X::hidpiSize(130);
	int32_t slW = effects.w - X::hidpiSize(130) - X::hidpiSize(56);
	RoundSlider* sls[4] = { roundSl, titleSl, frameSl, shadowSl };
	for(int i=0; i<4; i++) {
		int32_t ey = effects.y + X::hidpiSize(4) + i*erH;
		placeChild(sls[i], slX, ey + (erH - slH)/2, slW, slH);
	}

	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void WmPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t pick, desk, frame, effects, apply;
	int32_t secY1, secY2, secY3, secY4;
	wmCards(r.w, r.h, pick, desk, frame, effects, apply,
			secY1, secY2, secY3, secY4);
	pick.x += r.x; pick.y += r.y - scrollY;
	desk.x += r.x; desk.y += r.y - scrollY;
	frame.x += r.x; frame.y += r.y - scrollY;
	effects.x += r.x; effects.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY; secY3 -= scrollY; secY4 -= scrollY;

	int32_t fs = (int32_t)theme->basic.fontSize;
	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, pick.x + X::hidpiSize(4), secY1 + r.y, "WINDOW MANAGER", theme);
	drawCard(g, pick, theme);
	int32_t pickRowH = X::hidpiSize(36);
	graph_draw_text_font(g, pick.x + X::hidpiSize(12),
			pick.y + X::hidpiSize(4) + (pickRowH - fs)/2,
			"Window manager", theme->getFont(), fs, ink(theme));

	drawSectionTitle(g, desk.x + X::hidpiSize(4), secY2 + r.y, "DESKTOP", theme);
	drawCard(g, desk, theme);
	drawSectionTitle(g, frame.x + X::hidpiSize(4), secY3 + r.y, "FRAME", theme);
	drawCard(g, frame, theme);
	drawSectionTitle(g, effects.x + X::hidpiSize(4), secY4 + r.y, "EFFECTS", theme);
	drawCard(g, effects, theme);

	int32_t m = X::hidpiSize(8);
	int32_t rowY = desk.y + m + X::hidpiSize(112) + m;
	int32_t rowH = X::hidpiSize(30);
	graph_draw_text_font(g, desk.x + X::hidpiSize(12),
			rowY + (rowH - fs)/2, "Wallpaper", theme->getFont(), fs,
			ink(theme));

	int32_t frH = X::hidpiSize(30);
	const char* frameLabels[3] = { "Frame background", "Frame text", "Title font" };
	for(int i=0; i<3; i++) {
		int32_t fy = frame.y + X::hidpiSize(4) + i*frH;
		graph_draw_text_font(g, frame.x + X::hidpiSize(12),
				fy + (frH - fs)/2, frameLabels[i], theme->getFont(), fs,
				ink(theme));
		if(i > 0)
			drawRowSep(g, frame.x + X::hidpiSize(12), fy,
					frame.w - X::hidpiSize(24), theme);
	}

	int32_t erH = X::hidpiSize(28);
	const char* effLabels[4] = { "Corner radius", "Title height", "Frame width", "Shadow" };
	uint32_t vals[4] = {
		roundSl->getValue(),
		16 + titleSl->getValue(),
		frameSl->getValue(),
		shadowSl->getValue()
	};
	for(int i=0; i<4; i++) {
		int32_t ey = effects.y + X::hidpiSize(4) + i*erH;
		graph_draw_text_font(g, effects.x + X::hidpiSize(12),
				ey + (erH - fs)/2, effLabels[i], theme->getFont(), fs,
				ink(theme));
		char v[16];
		snprintf(v, sizeof(v), "%u", vals[i]);
		graph_draw_text_font(g, effects.x + effects.w - X::hidpiSize(40),
				ey + (erH - fs)/2, v, theme->getFont(), fs, subText(theme));
		if(i > 0)
			drawRowSep(g, effects.x + X::hidpiSize(12), ey,
					effects.w - X::hidpiSize(24), theme);
	}
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);
}

void WmPane::wmPick(ComboBox* box, int32_t index, void* arg) {
	((WmPane*)arg)->selectWm(box->getItem(index).c_str());
}

void WmPane::selectWm(const char* name) {
	if(name == NULL || name[0] == 0)
		return;
	/*persist + apply through the server conf: the xwm key moves and the
	  server loads the new WM's own theme pack and respawns it. A same-named
	  x theme pack follows the WM choice; the reverse never happens (the
	  Appearance page leaves the xwm key untouched)*/
	x_conf_info_t c;
	if(!setupLoadConf(&c))
		return;
	if(strcmp(c.xwm, name) == 0) {
		wmCombo->setSelected(name);
		update();
		return;
	}
	memset(c.xwm, 0, sizeof(c.xwm));
	strncpy(c.xwm, name, sizeof(c.xwm)-1);
	/*if /usr/x/themes carries a pack named after the WM, select it too so
	  the window colors/font match the new desktop in one switch*/
	char tpath[FS_FULL_NAME_MAX];
	snprintf(tpath, FS_FULL_NAME_MAX, "%s/%s/x/theme.json", X_THEME_ROOT, name);
	if(access(tpath, F_OK) == 0) {
		memset(c.theme, 0, sizeof(c.theme));
		strncpy(c.theme, name, sizeof(c.theme)-1);
	}
	if(setupSaveConf(&c) != 0)
		return;
	wmCombo->setSelected(name);
	/*the server already loaded the new WM's pack: refresh the page so
	  the colors/sliders show what is actually applied*/
	loadTheme();
}

void WmPane::swatchClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	ColorSwatch* btn = (ColorSwatch*)wd;
	WmPane* p = (WmPane*)arg;
	p->colorDialog->popup(wd->getWin(), 256, 160, "color", XWIN_STYLE_NO_RESIZE, btn);
	p->colorDialog->setColor(btn->getColor());
}

void WmPane::fontClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	WmPane* p = (WmPane*)arg;
	p->fontDialog->popup(wd->getWin(), 320, 320, "font", XWIN_STYLE_NO_RESIZE, wd);
}

void WmPane::wallClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	WmPane* p = (WmPane*)arg;
	LabelButton* btn = (LabelButton*)wd;
	std::string fname = btn->getLabel();
	char dir[FS_FULL_NAME_MAX];
	vfs_dir_name(fname.c_str(), dir, FS_FULL_NAME_MAX);
	p->fileDialog->setInitPath(dir);
	p->fileDialog->popup(wd->getWin(), 320, 320, "image", XWIN_STYLE_NO_RESIZE, wd);
}

void WmPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((WmPane*)arg)->applyTheme();
}

void WmPane::activate() {
	Pane::activate();
	loadTheme();
}

void WmPane::deactivate() {
	wmCombo->close();
	Pane::deactivate();
}

void WmPane::loadTheme() {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;
	x_conf_info_t c;
	if(setupLoadConf(&c)) {
		/*an unset xwm falls back to the default WM, never to a "none" choice*/
		const char* defwm = strrchr(X_DEFAULT_XWM, '/');
		std::string cur = c.xwm[0] != 0 ? c.xwm :
				(defwm != NULL ? defwm+1 : X_DEFAULT_XWM);
		/*installed WMs are the binaries under /sbin/x/xwm; a desktop always
		  runs one of them. The theme packs under /usr/x/xwm follow the WM
		  names and are not listed separately. The running WM is the
		  drop-down's default option.*/
		setupListChoices("/sbin/x/xwm", false, wmNames);
		wmCombo->setItems(wmNames);
		wmCombo->setDefault(cur);
	}
	proto_t out;
	PF->init(&out);
	if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_XWM_THEME, NULL, &out) != 0) {
		PF->clear(&out);
		return;
	}
	proto_read_to(&out, &themeCopy, sizeof(xwm_theme_t));
	PF->clear(&out);
	loaded = true;

	desktopSw->setColor(themeCopy.desktopBGColor);
	frameBgSw->setColor(themeCopy.frameBGColor);
	frameFgSw->setColor(themeCopy.frameFGColor);
	fontBtn->setLabel(themeCopy.fontName);
	wallBtn->setLabel(themeCopy.patternName);

	WidgetWin* win = getWin();
	if(win != NULL) {
		preview->dupTheme(win->getTheme());
		preview->getTheme()->basic.bgColor = themeCopy.desktopBGColor;
		preview->loadImage(themeCopy.patternName);
	}

	uint32_t v = logicalPx(themeCopy.round);
	if(v > 24) v = 24;
	roundSl->setValue(v);
	v = logicalPx(themeCopy.titleH);
	if(v < 16) v = 16;
	if(v > 48) v = 48;
	titleSl->setValue(v - 16);
	v = logicalPx(themeCopy.frameW);
	if(v > 16) v = 16;
	frameSl->setValue(v);
	v = logicalPx(themeCopy.shadow);
	if(v > 32) v = 32;
	shadowSl->setValue(v);
	update();
}

void WmPane::applyTheme() {
	if(!loaded)
		loadTheme();
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;
	themeCopy.desktopBGColor = desktopSw->getColor();
	themeCopy.frameBGColor = frameBgSw->getColor();
	themeCopy.frameFGColor = frameFgSw->getColor();
	memset(themeCopy.fontName, 0, FONT_NAME_MAX);
	strncpy(themeCopy.fontName, fontBtn->getLabel().c_str(), FONT_NAME_MAX-1);
	memset(themeCopy.patternName, 0, THEME_NAME_MAX);
	strncpy(themeCopy.patternName, wallBtn->getLabel().c_str(), THEME_NAME_MAX-1);
	themeCopy.round = x_hidpi_size(roundSl->getValue());
	themeCopy.titleH = x_hidpi_size(16 + titleSl->getValue());
	themeCopy.frameW = x_hidpi_size(frameSl->getValue());
	themeCopy.shadow = x_hidpi_size(shadowSl->getValue());
	/*the title font tracks the band height (2/3 of it), the same rule the
	  theme loader and XWM::updateTheme apply; without it the server's theme
	  copy keeps the old fontSize after a Title height change*/
	themeCopy.fontSize = themeCopy.titleH * 2 / 3;

	proto_t in;
	PF->init(&in)->add(&in, &themeCopy, sizeof(xwm_theme_t));
	dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_XWM_THEME, &in, NULL);
	PF->clear(&in);

	/* keep the settings across reboots: xwm picks them up from the user's
	   .setup dir at the next session start (tagged with the WM name so a
	   later WM switch does not inherit this WM's tweaks)*/
	x_conf_info_t c;
	const char* wm = setupLoadConf(&c) ? c.xwm : "";
	setupSaveXwmTheme(&themeCopy, wm);
}

bool WmPane::handleDialog(XWin* from, int res, void* arg) {
	if(from == colorDialog &&
			(arg == desktopSw || arg == frameBgSw || arg == frameFgSw)) {
		if(res == Dialog::RES_OK) {
			uint32_t color = colorDialog->getColor();
			uint8_t alpha = colorDialog->getTransparent();
			color = (color & 0x00ffffff) | ((uint32_t)alpha << 24);
			ColorSwatch* btn = (ColorSwatch*)arg;
			btn->setColor(color);
			if(arg == desktopSw) {
				preview->getTheme()->basic.bgColor = color;
				preview->update();
			}
		}
		return true;
	}
	if(from == fontDialog && arg == fontBtn) {
		if(res == Dialog::RES_OK)
			fontBtn->setLabel(fontDialog->getResult());
		return true;
	}
	if(from == fileDialog && arg == wallBtn) {
		if(res == Dialog::RES_OK) {
			std::string fname = fileDialog->getResult();
			wallBtn->setLabel(fname);
			preview->loadImage(fname.c_str());
		}
		return true;
	}
	return false;
}

}