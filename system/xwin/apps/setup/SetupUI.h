#ifndef SETUP_UI_H
#define SETUP_UI_H

#include <Widget/WidgetWin.h>
#include <Widget/Container.h>
#include <Widget/RoundButton.h>
#include <Widget/LabelButton.h>
#include <Widget/Slider.h>
#include <x++/X.h>
#include <x/xcntl.h>
#include <string>
#include <vector>

namespace Ewok {

/* ---------------- macOS-style design language ----------------
   Two color families, because the window chrome and the document area
   are themed independently (bgColor/fgColor vs docBGColor/docFGColor).
   The sidebar lives on the window family; every pane lives on the
   document family. Mixing them (e.g. fgColor text on docBGColor) is what
   made content unreadable on light-sidebar/dark-content themes.
   Only the sidebar icon badges carry fixed hues, the way macOS System
   Settings keeps its colorful icons. */

uint32_t mixColor(uint32_t a, uint32_t b, int pct); /* pct% of a over b */

/* window / sidebar family */
inline uint32_t sideBG(XTheme* t)   { return t->basic.bgColor; }
inline uint32_t sideInk(XTheme* t)  { return t->basic.fgColor; }
inline uint32_t sideSub(XTheme* t)  { return mixColor(t->basic.fgColor, t->basic.bgColor, 62); }
inline uint32_t sideHair(XTheme* t) { return mixColor(t->basic.fgColor, t->basic.bgColor, 16); }

/* document / content family */
inline uint32_t contentBG(XTheme* t) { return t->basic.docBGColor; }
inline uint32_t ink(XTheme* t)       { return t->basic.docFGColor; }
inline uint32_t subText(XTheme* t)   { return mixColor(t->basic.docFGColor, t->basic.docBGColor, 72); }
inline uint32_t dimText(XTheme* t)   { return mixColor(t->basic.docFGColor, t->basic.docBGColor, 40); }
inline uint32_t hairline(XTheme* t)  { return mixColor(t->basic.docFGColor, t->basic.docBGColor, 20); }
/* elevated card surface: always a step lighter than the content field,
   near-white on light themes and a lifted gray on dark themes */
uint32_t cardBG(XTheme* t);

enum {
	ICON_WIFI = 0,
	ICON_ETHERNET,
	ICON_BT,
	ICON_APPEARANCE,
	ICON_DISPLAY,
	ICON_WM,
	ICON_TERM,
	ICON_X,
	ICON_LAUNCHER,
	ICON_COUNT
};

/* sidebar icon badge: rounded square in the item hue + white glyph */
void drawIconBadge(graph_t* g, int32_t x, int32_t y, int32_t size, int kind);
void drawWifiGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawEthGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawBtGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawCheckGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawLockGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawKeyGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawGearGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
void drawDisplayGlyph(graph_t* g, int32_t cx, int32_t cy, int32_t size, uint32_t color);
/* classic stepped signal bars, right-aligned at rightX, baseline baseY */
void drawSignalBars(graph_t* g, int32_t rightX, int32_t baseY, int32_t level,
		uint32_t fg, uint32_t dim);
int32_t rssiBars(int32_t rssi);

void drawCard(graph_t* g, const grect_t& r, XTheme* theme);
void drawSectionTitle(graph_t* g, int32_t x, int32_t y, const char* text, XTheme* theme);
void drawRowSep(graph_t* g, int32_t x, int32_t y, int32_t w, XTheme* theme);

/* ---------------- shared x.json conf helpers ----------------
   /etc/x/x.json is daemon-writable only, so every pane reads/writes the
   server config through xserverd (X_DCNTL_GET_CONF / SET_CONF). */

/* list the entries of a directory: subdirs when wantDirs, plain files
   otherwise; dotfiles and <name>.old deploy backups are skipped, sorted */
void setupListChoices(const char* path, bool wantDirs,
		std::vector<std::string>& out);
/* read the live conf; false when the server is unreachable or too old */
bool setupLoadConf(x_conf_info_t* conf);
/* persist + apply the conf; returns the server rc (0 = saved) */
int setupSaveConf(const x_conf_info_t* conf);

/* flat macOS-style push button that sits on the content surface:
   card-colored panel, hairline rim, document-family label. Keeps text
   readable on both light and dark content (the stock LabelButton pairs
   bgColor panel with fgColor text, which jars against docBGColor). */
class PaneButton: public LabelButton {
	bool tailToFit;
protected:
	void paintPanel(graph_t* g, XTheme* theme, const grect_t& r);
	void paintUp(graph_t* g, XTheme* theme, const grect_t& r);
	void paintDown(graph_t* g, XTheme* theme, const grect_t& r);
	void paintDisabled(graph_t* g, XTheme* theme, const grect_t& r);
	void drawLabel(graph_t* g, XTheme* theme, const grect_t& r, uint32_t color);
public:
	PaneButton(const std::string& label = ""):
			LabelButton(label), tailToFit(false) { }
	/*path-style label: when the text is wider than the button, show the
	  tail that fits with its end aligned to the right edge*/
	void setTailToFit(bool v) { tailToFit = v; }
};

/* ---------------- pane base ----------------
   A pane is a FIXED container: it paints the content background, the
   large page title and its cards, and places its child widgets by hand
   in onLayout() for pixel-exact macOS geometry. */
class Pane: public Container {
protected:
	std::string title;
	bool active;
	/*vertical scroll of the card column when the pane is too short:
	  the cards live in a view between the page title and the pinned
	  Apply band; children are placed clipped to that view so nothing
	  overlaps the Apply row or spills over the title*/
	int32_t scrollY;
	int32_t contentH;   /*natural card-column height, set by onLayout*/
	bool dragging;
	gpos_t dragLast;
	/*scrollbar thumb drag*/
	bool sbDragging;
	int32_t sbGrabOff;
	/*pinned footnote above the Apply row; wraps to the content width
	  when the page is too narrow, growing the Apply band instead of
	  overflowing into the view*/
	std::string hint;

	int32_t pad() const     { return X::hidpiSize(20); }
	int32_t headerH() const { return X::hidpiSize(52); }
	/*pinned bottom band: Apply button + bottom pad + wrapped hint lines*/
	int32_t applyBandH();
	int32_t applyBandH(XTheme* theme, int32_t w) const;
	int32_t hintLineH(XTheme* theme) const;
	void wrapText(XTheme* theme, int32_t avail, const char* text,
			std::vector<std::string>& lines) const;
	int32_t viewTop() const { return headerH(); }
	int32_t viewH() {
		int32_t v = area.h - viewTop() - applyBandH();
		return v > 0 ? v : 0;
	}
	int32_t maxScroll() {
		int32_t m = contentH - viewH();
		return m > 0 ? m : 0;
	}
	void clampScroll();
	void scrollBy(int32_t dy);
	void scrollTo(int32_t y);
	grect_t viewRect(const grect_t& r);
	/*clip the card painting to the view, honoring an incoming clip
	  (the container restores our surface beneath a dirty child)*/
	void clipView(graph_t* g, const grect_t& r);
	/*place a child at its natural (unscrolled) content coords, shrunk
	  to the visible part of the view; hidden when fully outside*/
	void placeChild(Widget* wd, int32_t x, int32_t y, int32_t w, int32_t h);
	/*thin scrollbar in the right margin of the view, shown only while
	  the card column overflows; thumb tracks scrollY and is draggable*/
	int32_t sbX() const { return area.w - X::hidpiSize(12); }
	int32_t sbW() const { return X::hidpiSize(6); }
	grect_t scrollThumbRect();
	void drawScrollBar(graph_t* g, XTheme* theme, const grect_t& r);
	/* footnote hint above the bottom Apply row, word-wrapped to the
	   content width. The Apply button owns that row's right edge, so a
	   hint drawn on the same row (the old layout) ran under the button
	   once it grew past the button's left edge. Above the row the hint
	   has the full content width. apply must already be in root
	   coordinates. */
	void drawApplyHint(graph_t* g, XTheme* theme, const grect_t& r,
			const grect_t& apply, const char* text);
	bool onEvent(xevent_t* ev);
public:
	Pane(const std::string& t);

	virtual void activate()   { active = true; scrollY = 0; layout(); update(); }
	virtual void deactivate() { active = false; dragging = false; sbDragging = false; }
	virtual void poll(uint32_t timerFPS, uint32_t timerSteps) { }
	/* return true when arg belongs to this pane's widgets */
	virtual bool handleDialog(XWin* from, int res, void* arg) { return false; }
	virtual Widget* focusWidget() { return NULL; }

	bool isActive() { return active; }
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

/* color swatch button: flat rounded chip showing the color with a hairline
   rim. Overrides the RoundButton bevel paints: the stock 3D ring shades the
   window bgColor, a lavender halo around a chip on the document-family
   card. The card surface under the chip's corners is restored by the
   container repaint, not painted here. */
class ColorSwatch: public RoundButton {
	uint32_t color;
protected:
	void paintPanel(graph_t* g, XTheme* theme, const grect_t& r);
	void paintUp(graph_t* g, XTheme* theme, const grect_t& r);
	void paintDown(graph_t* g, XTheme* theme, const grect_t& r);
	void paintDisabled(graph_t* g, XTheme* theme, const grect_t& r);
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
	void onResize();
public:
	RoundSlider(Widget* owner);
};

/*wallpaper preview: like Image, but an image smaller than the view is
  tiled outward from a centered first copy instead of drawn once; an
  image larger than the view keeps the center-crop behavior*/
class WallPreview: public Widget {
	graph_t* image;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	WallPreview();
	~WallPreview();
	bool loadImage(const char* fname);
};

}

#endif