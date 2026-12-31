#include "XlauncherPane.h"
#include <tinyjson/tinyjson.h>
#include <ewoksys/vfs.h>
#include <string.h>
#include <stdio.h>

namespace Ewok {

/* ---------------- live preview ---------------- */

DockPreview::DockPreview(): mode(XLAUNCHER_MODE_DOCK), itemSize(64), iconSize(48) { }

void DockPreview::syncConf(uint32_t m, uint32_t item, uint32_t icon) {
	mode = m;
	itemSize = item;
	iconSize = icon;
}

void DockPreview::setConf(uint32_t m, uint32_t item, uint32_t icon) {
	syncConf(m, item, icon);
	update();
}

void DockPreview::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	graph_fill_rect(g, r.x, r.y, r.w, r.h, cardBG(theme));
	int32_t iw = (int32_t)X::hidpiSize(itemSize);
	int32_t isz = (int32_t)X::hidpiSize(iconSize);
	if(iw < 1)
		iw = 1;
	if(isz > iw)
		isz = iw;
	int32_t m = (int32_t)X::hidpiSize(4);
	int32_t selRound = (int32_t)X::hidpiSize(8);

	if(mode == XLAUNCHER_MODE_TOOLBAR) {
		/* bottom toolbar: full-width strip with items packed from the
		   left edge, mirroring the launcher's toolbar geometry */
		int32_t stripH = iw;
		if(stripH > r.h)
			stripH = r.h;
		int32_t sy = r.y + r.h - stripH;
		graph_fill_round(g, r.x, sy, r.w, stripH,
				(int32_t)X::hidpiSize(6),
				mixColor(theme->basic.docFGColor, cardBG(theme), 8));
		if(isz > stripH)
			isz = stripH;
		int shown = r.w / iw;
		if(shown > 5)
			shown = 5;
		if(shown <= 0)
			shown = 1;
		int32_t boxH = stripH - 2*m;
		if(boxH < 1)
			boxH = 1;
		for(int i=0; i<shown; i++) {
			int32_t cx0 = r.x + i*iw;
			if(i == 0)
				graph_fill_round(g, cx0 + m, sy + m, iw - 2*m, boxH,
						selRound, theme->basic.selectBGColor);
			int32_t iconX = cx0 + (iw - isz)/2;
			int32_t iconY = sy + (stripH - isz)/2;
			drawIconBadge(g, iconX, iconY, isz, i % 7);
		}
		return;
	}

	/* sample items at the real dock geometry: the first cell carries the
	   selection highlight xlauncher paints over the active item */
	int shown = r.w / iw;
	if(shown > 5)
		shown = 5;
	if(shown <= 0)
		shown = 1;
	int32_t total = shown * iw;
	int32_t x0 = r.x + (r.w - total)/2;
	int32_t iy = r.y + (r.h - iw)/2;
	for(int i=0; i<shown; i++) {
		int32_t cx0 = x0 + i*iw;
		if(i == 0)
			graph_fill_round(g, cx0 + m, iy + m, iw - 2*m, iw - 2*m,
					selRound, theme->basic.selectBGColor);
		int32_t iconX = cx0 + (iw - isz)/2;
		int32_t iconY = iy + (iw - isz)/2;
		drawIconBadge(g, iconX, iconY, isz, i % 7);
	}
}

/* ---------------- pane ---------------- */

/* card geometry shared by layout and paint */
static void launcherCards(int32_t w, int32_t h,
		grect_t& dock, grect_t& prev, grect_t& apply,
		int32_t& secY1, int32_t& secY2) {
	int32_t p = X::hidpiSize(20);
	int32_t rowH = X::hidpiSize(36);
	secY1 = X::hidpiSize(52);
	dock.x = p; dock.y = secY1 + X::hidpiSize(18);
	dock.w = w - 2*p; dock.h = 3*rowH + X::hidpiSize(8);
	secY2 = dock.y + dock.h + X::hidpiSize(8);
	prev.x = p; prev.y = secY2 + X::hidpiSize(18);
	prev.w = w - 2*p; prev.h = X::hidpiSize(140);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

/* user overlay wins per key, xlauncher's own config supplies the rest */
static int confInt(json_var_t* user, json_var_t* res, const char* key, int def) {
	if(user != NULL) {
		json_var_t* v = json_var_find_var(user, key);
		if(v != NULL)
			return json_var_get_int(v);
	}
	return json_get_int_def(res, key, def);
}

static const char* confStr(json_var_t* user, json_var_t* res, const char* key, const char* def) {
	if(user != NULL) {
		json_var_t* v = json_var_find_var(user, key);
		if(v != NULL) {
			const char* s = json_var_get_str(v);
			if(s != NULL && s[0] != 0)
				return s;
		}
	}
	return json_get_str_def(res, key, def);
}

static uint32_t launcherItemMin(uint32_t mode) {
	return mode == XLAUNCHER_MODE_TOOLBAR ?
		LAUNCHER_TOOLBAR_ITEM_MIN : LAUNCHER_ITEM_MIN;
}

static uint32_t launcherItemDef(uint32_t mode) {
	return mode == XLAUNCHER_MODE_TOOLBAR ?
		LAUNCHER_TOOLBAR_ITEM_DEF : LAUNCHER_ITEM_DEF;
}

static uint32_t launcherIconDef(uint32_t mode) {
	return mode == XLAUNCHER_MODE_TOOLBAR ?
		LAUNCHER_TOOLBAR_ICON_DEF : LAUNCHER_ICON_DEF;
}

XlauncherPane::XlauncherPane(): Pane("Launcher"), loaded(false) {
	memset(&conf, 0, sizeof(conf));
	pendingMode = XLAUNCHER_MODE_DOCK;
	hint = "Apply updates the running launcher right away.";
	modeCombo = new ComboBox();
	modeCombo->addItem("Dock");
	modeCombo->addItem("Toolbar");
	modeCombo->setSelected(0);
	modeCombo->setSelectFunc(modePick, this);
	add(modeCombo);

	preview = new DockPreview();
	add(preview);

	itemSl = new RoundSlider(this);
	itemSl->setRange(LAUNCHER_ITEM_MAX - LAUNCHER_ITEM_MIN + 1);
	add(itemSl);
	iconSl = new RoundSlider(this);
	iconSl->setRange(LAUNCHER_ICON_MAX - LAUNCHER_ICON_MIN + 1);
	add(iconSl);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void XlauncherPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t dock, prev, apply;
	int32_t secY1, secY2;
	launcherCards(area.w, area.h, dock, prev, apply, secY1, secY2);
	contentH = prev.y + prev.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(36);
	int32_t bw = X::hidpiSize(170);
	int32_t bh = X::hidpiSize(30);
	int32_t maxBw = dock.w - X::hidpiSize(122);
	if(bw > maxBw)
		bw = maxBw;
	if(bw < X::hidpiSize(80))
		bw = X::hidpiSize(80);
	placeChild(modeCombo, dock.x + dock.w - X::hidpiSize(12) - bw,
			dock.y + X::hidpiSize(4) + (rowH - bh)/2, bw, bh);
	int32_t slH = X::hidpiSize(16);
	int32_t slX = dock.x + X::hidpiSize(130);
	int32_t slW = dock.w - X::hidpiSize(130) - X::hidpiSize(56);
	placeChild(itemSl, slX, dock.y + X::hidpiSize(4) + rowH + (rowH - slH)/2, slW, slH);
	placeChild(iconSl, slX, dock.y + X::hidpiSize(4) + 2*rowH + (rowH - slH)/2, slW, slH);

	int32_t m = X::hidpiSize(8);
	placeChild(preview, prev.x + m, prev.y + m, prev.w - 2*m, prev.h - 2*m);
	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void XlauncherPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t dock, prev, apply;
	int32_t secY1, secY2;
	launcherCards(r.w, r.h, dock, prev, apply, secY1, secY2);
	dock.x += r.x; dock.y += r.y - scrollY;
	prev.x += r.x; prev.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, dock.x + X::hidpiSize(4), secY1 + r.y, "LAUNCHER", theme);
	drawCard(g, dock, theme);
	drawSectionTitle(g, prev.x + X::hidpiSize(4), secY2 + r.y, "PREVIEW", theme);
	drawCard(g, prev, theme);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(36);
	const char* rowLabels[3] = { "Mode", "Item size", "Icon size" };
	for(int i=0; i<3; i++) {
		int32_t ry = dock.y + X::hidpiSize(4) + i*rowH;
		graph_draw_text_font(g, dock.x + X::hidpiSize(12), ry + (rowH - fs)/2,
				rowLabels[i], theme->getFont(), fs, ink(theme));
		if(i > 0)
			drawRowSep(g, dock.x + X::hidpiSize(12), ry,
					dock.w - X::hidpiSize(24), theme);
	}
	uint32_t itemMin = launcherItemMin(pendingMode);
	char v[16];
	snprintf(v, sizeof(v), "%u", itemMin + itemSl->getValue());
	graph_draw_text_font(g, dock.x + dock.w - X::hidpiSize(40),
			dock.y + X::hidpiSize(4) + rowH + (rowH - fs)/2, v,
			theme->getFont(), fs, subText(theme));
	snprintf(v, sizeof(v), "%u",
			(uint32_t)(LAUNCHER_ICON_MIN + iconSl->getValue()));
	graph_draw_text_font(g, dock.x + dock.w - X::hidpiSize(40),
			dock.y + X::hidpiSize(4) + 2*rowH + (rowH - fs)/2, v,
			theme->getFont(), fs, subText(theme));
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);

	/* children repaint after this: hand the preview the pending form and
	   sizes so mode/slider changes show up in the same frame */
	uint32_t item = itemMin + itemSl->getValue();
	uint32_t icon = LAUNCHER_ICON_MIN + iconSl->getValue();
	if(icon > item)
		icon = item;
	preview->syncConf(pendingMode, item, icon);
}

void XlauncherPane::modePick(ComboBox* box, int32_t index, void* arg) {
	(void)box;
	XlauncherPane* p = (XlauncherPane*)arg;
	p->setMode(index == 1 ? XLAUNCHER_MODE_TOOLBAR : XLAUNCHER_MODE_DOCK);
}

void XlauncherPane::setMode(uint32_t mode) {
	if(mode == pendingMode)
		return;
	pendingMode = mode;
	/* switching form snaps back to that form's default size: the dock is
	   larger, the bottom toolbar shorter */
	uint32_t itemMin = launcherItemMin(mode);
	uint32_t item = launcherItemDef(mode);
	if(item < itemMin) item = itemMin;
	if(item > LAUNCHER_ITEM_MAX) item = LAUNCHER_ITEM_MAX;
	uint32_t icon = launcherIconDef(mode);
	if(icon < LAUNCHER_ICON_MIN) icon = LAUNCHER_ICON_MIN;
	if(icon > LAUNCHER_ICON_MAX) icon = LAUNCHER_ICON_MAX;
	if(icon > item) icon = item;
	itemSl->setRange(LAUNCHER_ITEM_MAX - itemMin + 1);
	itemSl->setValue(item - itemMin);
	iconSl->setValue(icon - LAUNCHER_ICON_MIN);
	update();
}

void XlauncherPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((XlauncherPane*)arg)->applyConf();
}

void XlauncherPane::activate() {
	Pane::activate();
	loadConf();
}

void XlauncherPane::deactivate() {
	modeCombo->close();
	Pane::deactivate();
}

void XlauncherPane::loadConf() {
	json_var_t* res = json_parse_file("/usr/x/xlauncher/xlauncher.json");
	char path[FS_FULL_NAME_MAX];
	snprintf(path, FS_FULL_NAME_MAX, "%s/.setup/xlauncher/config.json",
			setupUserHome());
	json_var_t* user = json_parse_file(path);

	const char* modeStr = confStr(user, res, "mode", "dock");
	uint32_t mode = (strcmp(modeStr, "toolbar") == 0) ?
		XLAUNCHER_MODE_TOOLBAR : XLAUNCHER_MODE_DOCK;
	int item = confInt(user, res, "item_size", (int)launcherItemDef(mode));
	int icon = confInt(user, res, "icon_size", (int)launcherIconDef(mode));
	if(user != NULL)
		json_var_unref(user);
	if(res != NULL)
		json_var_unref(res);
	int itemMin = (int)launcherItemMin(mode);
	if(item < itemMin) item = itemMin;
	if(item > LAUNCHER_ITEM_MAX) item = LAUNCHER_ITEM_MAX;
	if(icon < LAUNCHER_ICON_MIN) icon = LAUNCHER_ICON_MIN;
	if(icon > LAUNCHER_ICON_MAX) icon = LAUNCHER_ICON_MAX;
	if(icon > item) icon = item;
	conf.mode = mode;
	conf.itemSize = (uint32_t)item;
	conf.iconSize = (uint32_t)icon;
	pendingMode = mode;
	loaded = true;

	modeCombo->setSelected(mode == XLAUNCHER_MODE_TOOLBAR ? 1 : 0);
	itemSl->setRange(LAUNCHER_ITEM_MAX - itemMin + 1);
	itemSl->setValue((uint32_t)(item - itemMin));
	iconSl->setValue((uint32_t)(icon - LAUNCHER_ICON_MIN));
	preview->setConf(conf.mode, conf.itemSize, conf.iconSize);
	update();
}

void XlauncherPane::applyConf() {
	if(!loaded)
		loadConf();
	uint32_t mode = pendingMode;
	uint32_t itemMin = launcherItemMin(mode);
	uint32_t item = itemMin + itemSl->getValue();
	if(item > LAUNCHER_ITEM_MAX)
		item = LAUNCHER_ITEM_MAX;
	uint32_t icon = LAUNCHER_ICON_MIN + iconSl->getValue();
	if(icon > item) {
		icon = item;
		iconSl->setValue(icon - LAUNCHER_ICON_MIN);
	}
	conf.mode = mode;
	conf.itemSize = item;
	conf.iconSize = icon;
	setupSaveXlauncherConf(&conf);
	preview->setConf(conf.mode, conf.itemSize, conf.iconSize);
}

}
