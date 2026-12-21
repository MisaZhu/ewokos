#include "XtermPane.h"
#include <tinyjson/tinyjson.h>
#include <ewoksys/vfs.h>
#include <string.h>
#include <stdio.h>

namespace Ewok {

/* ---------------- live preview ---------------- */

TermPreview::TermPreview(): font(NULL), fontSize(12),
		fgColor(0xffffffff), bgColor(0xff000000), transparent(0xff) {
	fontName[0] = 0;
}

TermPreview::~TermPreview() {
	if(font != NULL)
		font_free(font);
}

void TermPreview::syncConf(const char* fname, uint32_t size,
		uint32_t fg, uint32_t bg, uint8_t transp) {
	if(fname != NULL && strcmp(fontName, fname) != 0) {
		memset(fontName, 0, sizeof(fontName));
		strncpy(fontName, fname, FONT_NAME_MAX-1);
		if(font != NULL)
			font_free(font);
		font = font_new(fontName, true);
	}
	fontSize = size;
	fgColor = fg;
	bgColor = bg;
	transparent = transp;
	setAlpha(transparent != 0xff);
}

void TermPreview::setConf(const char* fname, uint32_t size,
		uint32_t fg, uint32_t bg, uint8_t transp) {
	syncConf(fname, size, fg, bg, transp);
	update();
}

void TermPreview::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	(void)theme;
	graph_fill_rect(g, r.x, r.y, r.w, r.h,
			(bgColor & 0x00ffffffu) | ((uint32_t)transparent << 24));
	if(font == NULL)
		return;

	static const char* lines[5] = {
		"misa@ewokos:~$ ls",
		"docs  projects  system",
		"misa@ewokos:~$ uname",
		"EwokOS aarch64 micro-kernel",
		"misa@ewokos:~$ "
	};
	uint32_t size = X::hidpiSize(fontSize);
	int32_t lh = (int32_t)size*13/10;
	int32_t x = r.x + X::hidpiSize(8);
	int32_t y = r.y + X::hidpiSize(6);
	int n = 0;
	for(int i=0; i<5; i++) {
		if(y + (int32_t)size > r.y + r.h - X::hidpiSize(4))
			break;
		graph_draw_text_font(g, x, y, lines[i], font, size, fgColor);
		y += lh;
		n = i+1;
	}
	/* block cursor sitting on the last prompt line */
	if(n > 0) {
		uint32_t tw = 0, th = 0;
		font_text_size(lines[n-1], font, size, &tw, &th);
		int32_t cw = font_get_width(font, size);
		int32_t cx = x + (int32_t)tw;
		if(cx + cw <= r.x + r.w - X::hidpiSize(4))
			graph_fill_rect(g, cx, y - lh, cw, (int32_t)size, fgColor);
	}
}

/* ---------------- pane ---------------- */

/* card geometry shared by layout and paint */
static void termCards(int32_t w, int32_t h,
		grect_t& font, grect_t& colors, grect_t& prev, grect_t& apply,
		int32_t& secY1, int32_t& secY2, int32_t& secY3) {
	int32_t p = X::hidpiSize(20);
	secY1 = X::hidpiSize(52);
	font.x = p; font.y = secY1 + X::hidpiSize(18);
	font.w = w - 2*p; font.h = 2*X::hidpiSize(36) + X::hidpiSize(8);
	secY2 = font.y + font.h + X::hidpiSize(8);
	colors.x = p; colors.y = secY2 + X::hidpiSize(18);
	colors.w = w - 2*p; colors.h = 2*X::hidpiSize(36) + X::hidpiSize(8);
	secY3 = colors.y + colors.h + X::hidpiSize(8);
	prev.x = p; prev.y = secY3 + X::hidpiSize(18);
	prev.w = w - 2*p; prev.h = X::hidpiSize(116);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

/* user overlay wins per key, xterm's own res config supplies the rest */
static int confInt(json_var_t* user, json_var_t* res, const char* key, int def) {
	if(user != NULL) {
		json_var_t* v = json_var_find_var(user, key);
		if(v != NULL)
			return json_var_get_int(v);
	}
	return json_get_int_def(res, key, def);
}

static const char* confStr(json_var_t* user, json_var_t* res,
		const char* key, const char* def) {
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

XtermPane::XtermPane(ColorDialog* cd, FontDialog* fd):
		Pane("Terminal"), colorDialog(cd), fontDialog(fd), loaded(false) {
	memset(&conf, 0, sizeof(conf));
	conf.transparent = 0xff;
	conf.maxRows = 1024;
	hint = "Apply saves the settings for new terminal windows.";

	preview = new TermPreview();
	add(preview);

	fontBtn = new PaneButton("system");
	fontBtn->setEventFunc(fontClick, this);
	add(fontBtn);
	sizeSl = new RoundSlider(this);
	sizeSl->setRange(25);      /* font size 8..32 logical */
	add(sizeSl);

	fgSw = new ColorSwatch();
	fgSw->setEventFunc(swatchClick, this);
	add(fgSw);
	bgSw = new ColorSwatch();
	bgSw->setEventFunc(swatchClick, this);
	add(bgSw);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void XtermPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t font, colors, prev, apply;
	int32_t secY1, secY2, secY3;
	termCards(area.w, area.h, font, colors, prev, apply, secY1, secY2, secY3);
	contentH = prev.y + prev.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(36);
	int32_t bw = X::hidpiSize(170);
	int32_t bh = X::hidpiSize(30);
	int32_t sw = X::hidpiSize(44);
	int32_t sh = X::hidpiSize(22);
	placeChild(fontBtn, font.x + font.w - X::hidpiSize(12) - bw,
			font.y + X::hidpiSize(4) + (rowH - bh)/2, bw, bh);
	int32_t slH = X::hidpiSize(16);
	int32_t slX = font.x + X::hidpiSize(130);
	int32_t slW = font.w - X::hidpiSize(130) - X::hidpiSize(56);
	placeChild(sizeSl, slX, font.y + X::hidpiSize(4) + rowH + (rowH - slH)/2, slW, slH);

	for(int i=0; i<2; i++) {
		int32_t ry = colors.y + X::hidpiSize(4) + i*rowH;
		ColorSwatch* s = (i == 0) ? fgSw : bgSw;
		placeChild(s, colors.x + colors.w - X::hidpiSize(12) - sw,
				ry + (rowH - sh)/2, sw, sh);
	}

	int32_t m = X::hidpiSize(8);
	placeChild(preview, prev.x + m, prev.y + m, prev.w - 2*m, prev.h - 2*m);
	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void XtermPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t font, colors, prev, apply;
	int32_t secY1, secY2, secY3;
	termCards(r.w, r.h, font, colors, prev, apply, secY1, secY2, secY3);
	font.x += r.x; font.y += r.y - scrollY;
	colors.x += r.x; colors.y += r.y - scrollY;
	prev.x += r.x; prev.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY; secY3 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, font.x + X::hidpiSize(4), secY1 + r.y, "FONT", theme);
	drawCard(g, font, theme);
	drawSectionTitle(g, colors.x + X::hidpiSize(4), secY2 + r.y, "COLORS", theme);
	drawCard(g, colors, theme);
	drawSectionTitle(g, prev.x + X::hidpiSize(4), secY3 + r.y, "PREVIEW", theme);
	drawCard(g, prev, theme);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(36);
	graph_draw_text_font(g, font.x + X::hidpiSize(12),
			font.y + X::hidpiSize(4) + (rowH - fs)/2,
			"Font", theme->getFont(), fs, ink(theme));
	drawRowSep(g, font.x + X::hidpiSize(12), font.y + X::hidpiSize(4) + rowH,
			font.w - X::hidpiSize(24), theme);
	int32_t sy = font.y + X::hidpiSize(4) + rowH;
	graph_draw_text_font(g, font.x + X::hidpiSize(12), sy + (rowH - fs)/2,
			"Size", theme->getFont(), fs, ink(theme));
	char v[16];
	snprintf(v, sizeof(v), "%u", 8 + sizeSl->getValue());
	graph_draw_text_font(g, font.x + font.w - X::hidpiSize(40),
			sy + (rowH - fs)/2, v, theme->getFont(), fs, subText(theme));

	const char* colorLabels[2] = { "Text", "Background" };
	for(int i=0; i<2; i++) {
		int32_t ry = colors.y + X::hidpiSize(4) + i*rowH;
		graph_draw_text_font(g, colors.x + X::hidpiSize(12), ry + (rowH - fs)/2,
				colorLabels[i], theme->getFont(), fs, ink(theme));
		if(i > 0)
			drawRowSep(g, colors.x + X::hidpiSize(12), ry,
					colors.w - X::hidpiSize(24), theme);
	}
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);

	/* children repaint after this: hand the preview the pending values so
	   slider drags and dialog results show up in the same frame */
	preview->syncConf(fontBtn->getLabel().c_str(), 8 + sizeSl->getValue(),
			fgSw->getColor(), bgSw->getColor(),
			(uint8_t)(bgSw->getColor() >> 24));
}

void XtermPane::fontClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	XtermPane* p = (XtermPane*)arg;
	p->fontDialog->popup(wd->getWin(), 320, 320, "font", XWIN_STYLE_NO_RESIZE, wd);
}

void XtermPane::swatchClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	ColorSwatch* btn = (ColorSwatch*)wd;
	XtermPane* p = (XtermPane*)arg;
	p->colorDialog->popup(wd->getWin(), 256, 160, "color", XWIN_STYLE_NO_RESIZE, btn);
	p->colorDialog->setColor(btn->getColor());
}

void XtermPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((XtermPane*)arg)->applyConf();
}

void XtermPane::activate() {
	Pane::activate();
	loadConf();
}

void XtermPane::loadConf() {
	json_var_t* res = json_parse_file("/apps/xterm/res/config.json");
	char path[FS_FULL_NAME_MAX];
	snprintf(path, FS_FULL_NAME_MAX, "%s/.setup/xterm/config.json", setupUserHome());
	json_var_t* user = json_parse_file(path);

	memset(conf.font, 0, sizeof(conf.font));
	strncpy(conf.font, confStr(user, res, "font", "system"), FONT_NAME_MAX-1);
	conf.fontSize = (uint32_t)confInt(user, res, "font_size", 12);
	conf.fgColor = (uint32_t)confInt(user, res, "fg_color", 0xffffffff);
	conf.bgColor = (uint32_t)confInt(user, res, "bg_color", 0xff000000);
	conf.transparent = (uint8_t)confInt(user, res, "transparent", 255);
	conf.charSpace = confInt(user, res, "char_space", 0);
	conf.lineSpace = confInt(user, res, "line_space", 0);
	conf.maxRows = (uint32_t)confInt(user, res, "max_rows", 1024);
	if(user != NULL)
		json_var_unref(user);
	if(res != NULL)
		json_var_unref(res);
	loaded = true;

	fontBtn->setLabel(conf.font);
	uint32_t sz = conf.fontSize;
	if(sz < 8) sz = 8;
	if(sz > 32) sz = 32;
	sizeSl->setValue(sz - 8);
	fgSw->setColor(conf.fgColor);
	bgSw->setColor((conf.bgColor & 0x00ffffffu) |
			((uint32_t)conf.transparent << 24));
	preview->setConf(conf.font, conf.fontSize, conf.fgColor,
			conf.bgColor, conf.transparent);
	update();
}

void XtermPane::applyConf() {
	if(!loaded)
		loadConf();
	memset(conf.font, 0, sizeof(conf.font));
	strncpy(conf.font, fontBtn->getLabel().c_str(), FONT_NAME_MAX-1);
	conf.fontSize = 8 + sizeSl->getValue();
	conf.fgColor = fgSw->getColor();
	conf.bgColor = bgSw->getColor() & 0x00ffffffu;
	conf.transparent = (uint8_t)(bgSw->getColor() >> 24);
	setupSaveXtermConf(&conf);
}

bool XtermPane::handleDialog(XWin* from, int res, void* arg) {
	if(from == colorDialog && (arg == fgSw || arg == bgSw)) {
		if(res == Dialog::RES_OK) {
			uint32_t color = colorDialog->getColor();
			uint8_t alpha = colorDialog->getTransparent();
			color = (color & 0x00ffffff) | ((uint32_t)alpha << 24);
			((ColorSwatch*)arg)->setColor(color);
			update();
		}
		return true;
	}
	if(from == fontDialog && arg == fontBtn) {
		if(res == Dialog::RES_OK) {
			fontBtn->setLabel(fontDialog->getResult());
			update();
		}
		return true;
	}
	return false;
}

}