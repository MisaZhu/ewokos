#ifndef SETUP_UI_H
#define SETUP_UI_H

#include <Widget/WidgetWin.h>
#include <Widget/Container.h>
#include <Widget/RoundButton.h>
#include <Widget/Slider.h>
#include <x++/X.h>
#include <string>

namespace Ewok {

/* ---------------- macOS-style design language ----------------
   Everything derives from the live system theme so the app follows
   light/dark themes; only the sidebar icon badges carry fixed hues
   (the way macOS System Settings keeps its colorful icons). */

uint32_t mixColor(uint32_t a, uint32_t b, int pct); /* pct% of a over b */

inline uint32_t sideBG(XTheme* t)    { return t->basic.bgColor; }
inline uint32_t contentBG(XTheme* t) { return t->basic.docBGColor; }
inline uint32_t cardBG(XTheme* t)    { return mixColor(t->basic.bgColor, t->basic.docBGColor, 22); }
inline uint32_t hairline(XTheme* t)  { return mixColor(t->basic.fgColor, t->basic.docBGColor, 14); }
inline uint32_t subText(XTheme* t)   { return mixColor(t->basic.fgColor, t->basic.docBGColor, 58); }

enum {
	ICON_WIFI = 0,
	ICON_BT,
	ICON_APPEARANCE,
	ICON_WM
};

/* sidebar icon badge: rounded square in the item hue + white glyph */
void drawIconBadge(graph_t* g, int32_t x, int32_t y, int32_t size, int kind);
void drawWifiGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawBtGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawCheckGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawLockGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawKeyGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawGearGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
/* classic stepped signal bars, right-aligned at rightX, baseline baseY */
void drawSignalBars(graph_t* g, int32_t rightX, int32_t baseY, int32_t level,
		uint32_t fg, uint32_t dim);
int32_t rssiBars(int32_t rssi);

void drawCard(graph_t* g, const grect_t& r, XTheme* theme);
void drawSectionTitle(graph_t* g, int32_t x, int32_t y, const char* text, XTheme* theme);
void drawRowSep(graph_t* g, int32_t x, int32_t y, int32_t w, XTheme* theme);

/* ---------------- pane base ----------------
   A pane is a FIXED container: it paints the content background, the
   large page title and its cards, and places its child widgets by hand
   in onLayout() for pixel-exact macOS geometry. */
class Pane: public Container {
protected:
	std::string title;
	bool active;

	int32_t pad() const     { return X::hidpiSize(20); }
	int32_t headerH() const { return X::hidpiSize(52); }
public:
	Pane(const std::string& t);

	virtual void activate()   { active = true; update(); }
	virtual void deactivate() { active = false; }
	virtual void poll(uint32_t timerFPS, uint32_t timerSteps) { }
	/* return true when arg belongs to this pane's widgets */
	virtual bool handleDialog(XWin* from, int res, void* arg) { return false; }
	virtual Widget* focusWidget() { return NULL; }

	bool isActive() { return active; }
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

/* color swatch button (rounded chip showing the color, hairline rim) */
class ColorSwatch: public RoundButton {
	uint32_t color;
protected:
	void paintPanel(graph_t* g, XTheme* theme, const grect_t& r);
public:
	ColorSwatch();
	void setColor(uint32_t c);
	uint32_t getColor() { return color; }
};

/* macOS-style slider: groove track, accent fill, round white knob.
   value = getValue() in [0, range); owner pane repaints on change. */
class RoundSlider: public Slider {
	Widget* owner;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r);
	void drawPos(graph_t* g, XTheme* theme, const grect_t& r);
	void onPosChange();
public:
	RoundSlider(Widget* owner);
};

}

#endif