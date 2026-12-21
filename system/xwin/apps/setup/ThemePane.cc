#include "ThemePane.h"
#include "SetupStore.h"
#include <ewoksys/vdevice.h>
#include <string.h>

namespace Ewok {

static const char* rowLabels[4] = {
	"Window background",
	"Window text",
	"Document background",
	"Document text"
};

static void themeCards(int32_t w, int32_t h,
		grect_t& pick, grect_t& colors, grect_t& font, grect_t& apply,
		int32_t& secY1, int32_t& secY2, int32_t& secY3) {
	int32_t p = X::hidpiSize(20);
	int32_t rowH = X::hidpiSize(36);
	secY1 = X::hidpiSize(52);
	pick.x = p; pick.y = secY1 + X::hidpiSize(18);
	pick.w = w - 2*p; pick.h = rowH + X::hidpiSize(8);
	secY2 = pick.y + pick.h + X::hidpiSize(8);
	colors.x = p; colors.y = secY2 + X::hidpiSize(18);
	colors.w = w - 2*p; colors.h = 4*rowH + X::hidpiSize(8);
	secY3 = colors.y + colors.h + X::hidpiSize(8);
	font.x = p; font.y = secY3 + X::hidpiSize(18);
	font.w = w - 2*p; font.h = X::hidpiSize(44);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

ThemePane::ThemePane(ColorDialog* cd, FontDialog* fd):
		Pane("Appearance"), colorDialog(cd), fontDialog(fd),
		menu(NULL), loaded(false) {
	memset(&themeCopy, 0, sizeof(themeCopy));
	hint = "Changes preview instantly. Apply to keep them.";
	themeBtn = new PaneButton("");
	themeBtn->setEventFunc(themeClick, this);
	add(themeBtn);
	for(int i=0; i<4; i++) {
		swatches[i] = new ColorSwatch();
		swatches[i]->setEventFunc(swatchClick, this);
		add(swatches[i]);
	}
	fontBtn = new PaneButton("system");
	fontBtn->setEventFunc(fontClick, this);
	add(fontBtn);
	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void ThemePane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t pick, colors, font, apply;
	int32_t secY1, secY2, secY3;
	themeCards(area.w, area.h, pick, colors, font, apply, secY1, secY2, secY3);
	contentH = font.y + font.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(36);
	int32_t bw = X::hidpiSize(170);
	int32_t bh = X::hidpiSize(30);
	placeChild(themeBtn, pick.x + pick.w - X::hidpiSize(12) - bw,
			pick.y + X::hidpiSize(4) + (rowH - bh)/2, bw, bh);

	int32_t sw = X::hidpiSize(44);
	int32_t sh = X::hidpiSize(22);
	for(int i=0; i<4; i++) {
		int32_t ry = colors.y + X::hidpiSize(4) + i*rowH;
		placeChild(swatches[i], colors.x + colors.w - X::hidpiSize(12) - sw,
				ry + (rowH - sh)/2, sw, sh);
	}
	int32_t fw = X::hidpiSize(170);
	int32_t fh = X::hidpiSize(30);
	placeChild(fontBtn, font.x + font.w - X::hidpiSize(12) - fw,
			font.y + (font.h - fh)/2, fw, fh);
	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void ThemePane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t pick, colors, font, apply;
	int32_t secY1, secY2, secY3;
	themeCards(r.w, r.h, pick, colors, font, apply, secY1, secY2, secY3);
	pick.x += r.x; pick.y += r.y - scrollY;
	colors.x += r.x; colors.y += r.y - scrollY;
	font.x += r.x; font.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY; secY3 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, pick.x + X::hidpiSize(4), secY1 + r.y, "THEME", theme);
	drawCard(g, pick, theme);
	drawSectionTitle(g, colors.x + X::hidpiSize(4), secY2 + r.y, "COLORS", theme);
	drawCard(g, colors, theme);
	drawSectionTitle(g, font.x + X::hidpiSize(4), secY3 + r.y, "FONT", theme);
	drawCard(g, font, theme);

	int32_t rowH = X::hidpiSize(36);
	graph_draw_text_font(g, pick.x + X::hidpiSize(12),
			pick.y + X::hidpiSize(4) + (rowH - (int32_t)theme->basic.fontSize)/2,
			"Theme", theme->getFont(), theme->basic.fontSize, ink(theme));
	for(int i=0; i<4; i++) {
		int32_t ry = colors.y + X::hidpiSize(4) + i*rowH;
		graph_draw_text_font(g, colors.x + X::hidpiSize(12),
				ry + (rowH - (int32_t)theme->basic.fontSize)/2,
				rowLabels[i], theme->getFont(), theme->basic.fontSize,
				ink(theme));
		if(i > 0)
			drawRowSep(g, colors.x + X::hidpiSize(12), ry,
					colors.w - X::hidpiSize(24), theme);
	}
	graph_draw_text_font(g, font.x + X::hidpiSize(12),
			font.y + (font.h - (int32_t)theme->basic.fontSize)/2,
			"System font", theme->getFont(), theme->basic.fontSize,
			ink(theme));
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);
}

void ThemePane::themeClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((ThemePane*)arg)->popupThemeMenu(wd);
}

void ThemePane::themeMenuPick(MenuItem* item, void* arg) {
	((ThemePane*)arg)->selectTheme(item->title.c_str());
}

void ThemePane::popupThemeMenu(Widget* anchor) {
	if(menu != NULL) {
		delete menu;
		menu = NULL;
	}
	setupListChoices(X_THEME_ROOT, true, themeNames);
	if(themeNames.empty())
		return;

	menu = new Menu();
	menu->setItemSize(X::hidpiSize(24));
	for(uint32_t i=0; i<themeNames.size(); i++)
		menu->add(i, themeNames[i], NULL, NULL, themeMenuPick, this);
	grect_t sa = anchor->getScreenArea(false);
	menu->popup(getWin(), sa.x, sa.y + sa.h, X::hidpiSize(200),
			themeNames.size()*menu->getItemSize(), "menu", XWIN_STYLE_NO_TITLE);
	menu->pop();
}

void ThemePane::selectTheme(const char* name) {
	if(name == NULL || name[0] == 0)
		return;
	/*persist + apply through the server conf: only the theme key moves,
	  the xwm side is keyed by the WM's own name and stays untouched*/
	x_conf_info_t c;
	if(!setupLoadConf(&c))
		return;
	if(strcmp(c.theme, name) == 0) {
		themeBtn->setLabel(name);
		update();
		return;
	}
	memset(c.theme, 0, sizeof(c.theme));
	strncpy(c.theme, name, sizeof(c.theme)-1);
	if(setupSaveConf(&c) != 0)
		return;
	themeBtn->setLabel(name);
	/*the server reloaded the pack from disk: refresh the swatches/font
	  from the new live theme so the page shows what is actually applied*/
	loadTheme();
}

void ThemePane::swatchClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	ColorSwatch* btn = (ColorSwatch*)wd;
	ThemePane* p = (ThemePane*)arg;
	p->colorDialog->popup(wd->getWin(), 256, 160, "color", XWIN_STYLE_NO_RESIZE, btn);
	p->colorDialog->setColor(btn->getColor());
}

void ThemePane::fontClick(Widget* wd, xevent_t* evt, void* arg) {
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	ThemePane* p = (ThemePane*)arg;
	p->fontDialog->popup(wd->getWin(), 320, 320, "font", XWIN_STYLE_NO_RESIZE, wd);
}

void ThemePane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((ThemePane*)arg)->applyTheme();
}

void ThemePane::activate() {
	Pane::activate();
	loadTheme();
}

void ThemePane::loadTheme() {
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;
	x_conf_info_t c;
	if(setupLoadConf(&c))
		themeBtn->setLabel(c.theme);
	proto_t out;
	PF->init(&out);
	if(dev_cntl_by_pid(xserv_pid, X_DCNTL_GET_THEME, NULL, &out) != 0) {
		PF->clear(&out);
		return;
	}
	proto_read_to(&out, &themeCopy, sizeof(x_theme_t));
	PF->clear(&out);
	loaded = true;

	swatches[0]->setColor(themeCopy.bgColor);
	swatches[1]->setColor(themeCopy.fgColor);
	swatches[2]->setColor(themeCopy.docBGColor);
	swatches[3]->setColor(themeCopy.docFGColor);
	fontBtn->setLabel(themeCopy.fontName);
	update();
}

void ThemePane::applyTheme() {
	if(!loaded)
		loadTheme();
	int xserv_pid = dev_get_pid("/dev/x");
	if(xserv_pid < 0)
		return;
	themeCopy.bgColor = swatches[0]->getColor();
	themeCopy.fgColor = swatches[1]->getColor();
	themeCopy.docBGColor = swatches[2]->getColor();
	themeCopy.docFGColor = swatches[3]->getColor();
	memset(themeCopy.fontName, 0, FONT_NAME_MAX);
	strncpy(themeCopy.fontName, fontBtn->getLabel().c_str(), FONT_NAME_MAX-1);
	themeCopy.uuid++;

	proto_t in;
	PF->init(&in)->add(&in, &themeCopy, sizeof(x_theme_t));
	dev_cntl_by_pid(xserv_pid, X_DCNTL_SET_THEME, &in, NULL);
	PF->clear(&in);

	/* keep the settings across reboots: xwm picks them up from the user's
	   .setup dir at the next session start */
	setupSaveXTheme(&themeCopy);
}

void ThemePane::previewColor(int idx, uint32_t color) {
	WidgetWin* win = getWin();
	if(win == NULL)
		return;
	XTheme* theme = win->getTheme();
	switch(idx) {
	case 0: theme->basic.bgColor = color; break;
	case 1: theme->basic.fgColor = color; break;
	case 2: theme->basic.docBGColor = color; break;
	case 3: theme->basic.docFGColor = color; break;
	}
	win->getRoot()->update();
	win->repaint();
}

bool ThemePane::handleDialog(XWin* from, int res, void* arg) {
	int idx = -1;
	for(int i=0; i<4; i++) {
		if(arg == swatches[i])
			idx = i;
	}
	if(idx >= 0 && from == colorDialog) {
		if(res == Dialog::RES_OK) {
			uint32_t color = colorDialog->getColor();
			uint8_t alpha = colorDialog->getTransparent();
			color = (color & 0x00ffffff) | ((uint32_t)alpha << 24);
			swatches[idx]->setColor(color);
			previewColor(idx, color);
		}
		return true;
	}
	if(arg == fontBtn && from == fontDialog) {
		if(res == Dialog::RES_OK) {
			fontBtn->setLabel(fontDialog->getResult());
			WidgetWin* win = getWin();
			if(win != NULL) {
				XTheme* theme = win->getTheme();
				memset(theme->basic.fontName, 0, FONT_NAME_MAX);
				strncpy(theme->basic.fontName, fontDialog->getResult().c_str(), FONT_NAME_MAX-1);
				theme->setFont(theme->basic.fontName, theme->basic.fontSize);
				win->getRoot()->update();
				win->repaint();
			}
		}
		return true;
	}
	return false;
}

}