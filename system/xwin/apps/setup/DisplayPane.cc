#include "DisplayPane.h"
#include <ewoksys/vdevice.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace Ewok {

#define BRIGHT_MIN 8
#define BRIGHT_MAX 255
#define BRIGHT_RANGE (BRIGHT_MAX - BRIGHT_MIN + 1)

static const struct {
	const char* label;
	uint32_t sec;
} sleepChoices[] = {
	{ "30 seconds", 30 },
	{ "1 minute", 60 },
	{ "2 minutes", 120 },
	{ "5 minutes", 300 },
	{ "10 minutes", 600 },
	{ "30 minutes", 1800 },
	{ "Never", 0 }
};
#define SLEEP_CHOICE_COUNT (sizeof(sleepChoices)/sizeof(sleepChoices[0]))

static bool parseFieldInt(const char* text, const char* key, int* out) {
	if(text == NULL)
		return false;
	const char* p = strstr(text, key);
	if(p == NULL)
		return false;
	p += strlen(key);
	int v = 0;
	int n = 0;
	while(*p >= '0' && *p <= '9') {
		v = v*10 + (*p - '0');
		p++;
		n++;
	}
	if(n == 0)
		return false;
	*out = v;
	return true;
}

static void displayCards(int32_t w, int32_t h,
		grect_t& power, grect_t& bright, grect_t& apply,
		int32_t& secY1, int32_t& secY2) {
	int32_t p = X::hidpiSize(20);
	int32_t rowH = X::hidpiSize(36);
	secY1 = X::hidpiSize(52);
	power.x = p; power.y = secY1 + X::hidpiSize(18);
	power.w = w - 2*p; power.h = rowH + X::hidpiSize(8);
	secY2 = power.y + power.h + X::hidpiSize(8);
	bright.x = p; bright.y = secY2 + X::hidpiSize(18);
	bright.w = w - 2*p; bright.h = rowH + X::hidpiSize(8);
	apply.w = X::hidpiSize(96); apply.h = X::hidpiSize(32);
	apply.x = w - p - apply.w; apply.y = h - p - apply.h;
}

DisplayPane::DisplayPane(): Pane("Display") {
	hint = "Apply saves the settings to powerd.";

	for(uint32_t i=0; i<SLEEP_CHOICE_COUNT; i++)
		sleepSecs.push_back(sleepChoices[i].sec);

	sleepCombo = new ComboBox();
	for(uint32_t i=0; i<SLEEP_CHOICE_COUNT; i++)
		sleepCombo->addItem(sleepChoices[i].label);
	sleepCombo->setSelected(3);
	add(sleepCombo);

	brightSl = new RoundSlider(this);
	brightSl->setRange(BRIGHT_RANGE);
	brightSl->setValue(200 - BRIGHT_MIN);
	add(brightSl);

	applyBtn = new PaneButton("Apply");
	applyBtn->setEventFunc(applyClick, this);
	add(applyBtn);
}

void DisplayPane::onLayout() {
	if(area.w <= 0 || area.h <= 0)
		return;
	grect_t power, bright, apply;
	int32_t secY1, secY2;
	displayCards(area.w, area.h, power, bright, apply, secY1, secY2);
	contentH = bright.y + bright.h + pad() - viewTop();
	clampScroll();

	int32_t rowH = X::hidpiSize(36);
	int32_t bw = X::hidpiSize(170);
	int32_t bh = X::hidpiSize(30);
	int32_t maxBw = power.w - X::hidpiSize(160);
	if(bw > maxBw)
		bw = maxBw;
	if(bw < X::hidpiSize(80))
		bw = X::hidpiSize(80);
	placeChild(sleepCombo, power.x + power.w - X::hidpiSize(12) - bw,
			power.y + X::hidpiSize(4) + (rowH - bh)/2, bw, bh);

	int32_t slH = X::hidpiSize(16);
	int32_t slX = bright.x + X::hidpiSize(130);
	int32_t slW = bright.w - X::hidpiSize(130) - X::hidpiSize(56);
	placeChild(brightSl, slX, bright.y + X::hidpiSize(4) + (rowH - slH)/2, slW, slH);

	applyBtn->setArea(apply.x, apply.y, apply.w, apply.h);
}

void DisplayPane::onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
	Pane::onRepaint(g, theme, r);
	grect_t power, bright, apply;
	int32_t secY1, secY2;
	displayCards(r.w, r.h, power, bright, apply, secY1, secY2);
	power.x += r.x; power.y += r.y - scrollY;
	bright.x += r.x; bright.y += r.y - scrollY;
	apply.x += r.x; apply.y += r.y;
	secY1 -= scrollY; secY2 -= scrollY;

	grect_t entry = g->clip;
	clipView(g, r);
	drawSectionTitle(g, power.x + X::hidpiSize(4), secY1 + r.y, "POWER", theme);
	drawCard(g, power, theme);
	drawSectionTitle(g, bright.x + X::hidpiSize(4), secY2 + r.y, "BRIGHTNESS", theme);
	drawCard(g, bright, theme);

	int32_t fs = (int32_t)theme->basic.fontSize;
	int32_t rowH = X::hidpiSize(36);
	graph_draw_text_font(g, power.x + X::hidpiSize(12),
			power.y + X::hidpiSize(4) + (rowH - fs)/2,
			"Turn off screen", theme->getFont(), fs, ink(theme));
	graph_draw_text_font(g, bright.x + X::hidpiSize(12),
			bright.y + X::hidpiSize(4) + (rowH - fs)/2,
			"Brightness", theme->getFont(), fs, ink(theme));

	int level = BRIGHT_MIN + (int)brightSl->getValue();
	char v[16];
	snprintf(v, sizeof(v), "%d%%", level*100/BRIGHT_MAX);
	graph_draw_text_font(g, bright.x + bright.w - X::hidpiSize(40),
			bright.y + X::hidpiSize(4) + (rowH - fs)/2,
			v, theme->getFont(), fs, subText(theme));
	graph_set_clip(g, entry.x, entry.y, entry.w, entry.h);

	if(!status.empty() && hint != status) {
		hint = status;
		layout();
	}
	drawApplyHint(g, theme, r, apply, hint.c_str());
	drawScrollBar(g, theme, r);
}

void DisplayPane::applyClick(Widget* wd, xevent_t* evt, void* arg) {
	(void)wd;
	if(evt->type != XEVT_MOUSE || evt->state != MOUSE_STATE_CLICK)
		return;
	((DisplayPane*)arg)->applyScreen();
}

void DisplayPane::activate() {
	status.clear();
	hint = "Apply saves the settings to powerd.";
	Pane::activate();
	loadScreen();
}

void DisplayPane::loadScreen() {
	int autosleep = -1;
	int brightness = -1;
	char* ret = dev_cmd("/dev/power0", "screen");
	if(ret != NULL) {
		parseFieldInt(ret, "autosleep=", &autosleep);
		parseFieldInt(ret, "brightness=", &brightness);
		free(ret);
	}
	if(brightness < 0) {
		char* br = dev_cmd("/dev/disp0", "brightness");
		if(br != NULL) {
			int q;
			if(sscanf(br, "brightness=%d", &q) == 1)
				brightness = q;
			free(br);
		}
	}
	if(autosleep < 0)
		autosleep = 300;
	if(brightness < 0)
		brightness = 200;
	if(brightness < BRIGHT_MIN)
		brightness = BRIGHT_MIN;
	if(brightness > BRIGHT_MAX)
		brightness = BRIGHT_MAX;

	int idx = -1;
	for(uint32_t i=0; i<sleepSecs.size(); i++) {
		if(sleepSecs[i] == (uint32_t)autosleep) {
			idx = (int)i;
			break;
		}
	}
	if(idx < 0) {
		char label[32];
		uint32_t sec = (uint32_t)autosleep;
		if(sec == 0)
			snprintf(label, sizeof(label), "Never");
		else if(sec % 60 == 0)
			snprintf(label, sizeof(label), "%u minutes", sec / 60);
		else
			snprintf(label, sizeof(label), "%u seconds", sec);
		sleepSecs.push_back(sec);
		sleepCombo->addItem(label);
		idx = (int)sleepSecs.size() - 1;
	}
	sleepCombo->setSelected(idx);
	brightSl->setValue((uint32_t)(brightness - BRIGHT_MIN));
	update();
}

void DisplayPane::applyScreen() {
	int idx = sleepCombo->getSelected();
	uint32_t sec = 300;
	if(idx >= 0 && idx < (int)sleepSecs.size())
		sec = sleepSecs[idx];
	int level = BRIGHT_MIN + (int)brightSl->getValue();

	char cmd[48];
	bool ok = true;
	snprintf(cmd, sizeof(cmd), "screen autosleep %u", (unsigned)sec);
	char* ret = dev_cmd("/dev/power0", cmd);
	if(ret == NULL || strncmp(ret, "autosleep=", 10) != 0)
		ok = false;
	if(ret != NULL)
		free(ret);

	snprintf(cmd, sizeof(cmd), "screen brightness %d", level);
	ret = dev_cmd("/dev/power0", cmd);
	if(ret == NULL || strncmp(ret, "brightness=", 11) != 0)
		ok = false;
	if(ret != NULL)
		free(ret);

	status = ok ? "Saved." : "Cannot apply screen settings.";
	update();
}

}
