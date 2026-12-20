#ifndef SETUP_XTERM_PANE_H
#define SETUP_XTERM_PANE_H

#include "SetupUI.h"
#include "SetupStore.h"
#include <Widget/Widget.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <font/font.h>

namespace Ewok {

/* live terminal mock: paints a sample session with the pending font and
   colors, so the pane shows what a new xterm window will look like */
class TermPreview: public Widget {
	font_t* font;
	char fontName[FONT_NAME_MAX];
	uint32_t fontSize;   /* logical pixels */
	uint32_t fgColor;
	uint32_t bgColor;
	uint8_t transparent;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
public:
	TermPreview();
	~TermPreview();
	/* adopt pending values without scheduling a repaint (the owner pane
	   syncs us inside its own onRepaint, children draw after it) */
	void syncConf(const char* font, uint32_t fontSize,
			uint32_t fg, uint32_t bg, uint8_t transparent);
	void setConf(const char* font, uint32_t fontSize,
			uint32_t fg, uint32_t bg, uint8_t transparent);
};

/* Terminal page: xterm font, size and colors with a live preview, Apply.
   Settings persist to .setup/xterm/config.json; new xterm windows overlay
   them onto their own res/config.json defaults. */
class XtermPane: public Pane {
	TermPreview* preview;
	PaneButton* fontBtn;
	RoundSlider* sizeSl;
	ColorSwatch* fgSw;
	ColorSwatch* bgSw;
	PaneButton* applyBtn;
	ColorDialog* colorDialog;
	FontDialog* fontDialog;
	xterm_conf_t conf;
	bool loaded;

	void loadConf();
	void applyConf();

	static void fontClick(Widget* wd, xevent_t* evt, void* arg);
	static void swatchClick(Widget* wd, xevent_t* evt, void* arg);
	static void applyClick(Widget* wd, xevent_t* evt, void* arg);
protected:
	void onLayout();
public:
	XtermPane(ColorDialog* cd, FontDialog* fd);
	void activate();
	bool handleDialog(XWin* from, int res, void* arg);
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r);
};

}

#endif