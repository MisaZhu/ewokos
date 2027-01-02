/* setup: macOS System Settings style preferences app.
   Left sidebar picks a page; the right side hosts Wi-Fi, Ethernet,
   Bluetooth, Appearance (xtheme), Window Manager (xwm theme),
   Terminal (xterm), X Server (x.json config) and Launcher (dock sizes)
   panes. */
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/List.h>
#include <Widget/Blank.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/FileDialog.h>

#include <x++/X.h>
#include <stdlib.h>
#include <ewoksys/klog.h>

#include "SetupUI.h"
#include "WifiPane.h"
#include "EthernetPane.h"
#include "BtPane.h"
#include "ThemePane.h"
#include "DisplayPane.h"
#include "WmPane.h"
#include "XtermPane.h"
#include "XPane.h"
#include "XlauncherPane.h"

using namespace Ewok;

static const char* itemLabels[9] = {
	"Wi-Fi", "Ethernet", "Bluetooth", "Appearance", "Display",
	"Window Manager", "Terminal", "X Server", "Launcher"
};
#define SETUP_ITEM_NUM 9

class SetupWin;

/* ---------------- sidebar ---------------- */

class SidebarList: public List {
	SetupWin* win;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, sideBG(theme));
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index < 0 || index >= SETUP_ITEM_NUM)
			return;
		uint32_t fg = theme->basic.fgColor;
		int32_t inset = X::hidpiSize(3);
		int32_t mx = X::hidpiSize(8);
		if(index == itemSelected) {
			graph_fill_round(g, r.x + mx, r.y + inset,
					r.w - 2*mx, r.h - 2*inset,
					X::hidpiSize(7), theme->basic.selectBGColor);
			fg = theme->basic.selectColor;
		}
		int32_t bs = X::hidpiSize(24);
		int32_t bx = r.x + mx + X::hidpiSize(8);
		drawIconBadge(g, bx, r.y + (r.h - bs)/2, bs, index);
		graph_draw_text_font(g, bx + bs + X::hidpiSize(10),
				r.y + (r.h - (int32_t)theme->basic.fontSize)/2,
				itemLabels[index], theme->getFont(), theme->basic.fontSize, fg);
	}

	void onSelect(int32_t index);
public:
	SidebarList(SetupWin* w): win(w) {
		setItemSize(X::hidpiSize(34));
		setItemNum(SETUP_ITEM_NUM);
	}
};

class Sidebar: public Container {
	SidebarList* list;
protected:
	void onLayout() {
		if(list == NULL)
			return;
		list->setArea(0, X::hidpiSize(84), area.w,
				SETUP_ITEM_NUM*X::hidpiSize(34) + X::hidpiSize(8));
	}
public:
	Sidebar(SetupWin* win): list(NULL) {
		setType(Container::FIXED);
		list = new SidebarList(win);
		add(list);
	}
	SidebarList* getList() { return list; }

	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, sideBG(theme));
		graph_line(g, r.x + r.w - 1, r.y, r.x + r.w - 1, r.y + r.h,
				sideHair(theme));

		/* header: machine name, left-aligned with the footer margin */
		int32_t tx = r.x + X::hidpiSize(16);
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(18), "EwokOS",
				theme->getFont(), theme->basic.fontSize + X::hidpiSize(2),
				sideInk(theme));
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(18) +
				theme->basic.fontSize + X::hidpiSize(4), "System Setup",
				theme->getFont(), theme->basic.fontSize, sideSub(theme));

		/*the footer needs a clear band below the last item: at the
		  window's minimum height the 9-item list reaches the bottom*/
		if(r.h >= X::hidpiSize(84) + SETUP_ITEM_NUM*X::hidpiSize(34) +
				X::hidpiSize(8) + X::hidpiSize(24))
			graph_draw_text_font(g, r.x + X::hidpiSize(16),
					r.y + r.h - X::hidpiSize(24), "setup  ·  EwokOS",
					theme->getFont(), theme->basic.fontSize - X::hidpiSize(2),
					mixColor(sideInk(theme), sideBG(theme), 55));
	}
};

/* ---------------- main window ---------------- */

class SetupWin: public WidgetWin {
	Sidebar* sidebar;
	Container* content;
	Pane* panes[SETUP_ITEM_NUM];
	int current;
	bool ready;
	/*deferred min-size clamp: on_resize runs under the paint lock, so it
	  only records the target; onTimer (event loop) performs the resize*/
	bool clampPending;
	int32_t clampW, clampH;
protected:
	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		/*the deferred min-size clamp runs here in the event loop, never
		  under the paint lock (see clampMinSize)*/
		if(clampPending) {
			clampPending = false;
			if(getRoot() != NULL)
				getRoot()->resizeTo(clampW, clampH);
			resizeTo(clampW, clampH);
		}
		if(ready && current >= 0)
			panes[current]->poll(timerFPS, timerSteps);
	}

	void onResize(void) {
		/*schedule the min-size clamp; the resize itself is deferred to
		  onTimer so it never runs under the paint lock*/
		clampMinSize();
		WidgetWin::onResize();
	}

	/*the pane layout needs room to unfold: never let the window shrink
	  below 600x400 logical pixels, capped to what the screen can actually
	  grant so the clamp converges in a single resize. on_resize runs under
	  the paint lock, so this only RECORDS the target (clampPending) and the
	  actual resize is performed by onTimer in the event loop. Maximized
	  windows are exempt, the screen itself may be smaller on tiny devices.*/
	bool clampMinSize() {
		xwin_t* cw = getCWin();
		if(cw->xinfo->state == XWIN_STATE_MAX)
			return false;
		grect_t desk;
		if(x_get_desktop_space(getDisplayIndex(), &desk) != 0)
			return false;
		/*geometry not published yet: decoration overhead unknown, skip
		  clamping to avoid an unreachable resize target*/
		if(cw->xinfo->winr.h <= 0)
			return false;
		int32_t minW = X::hidpiSize(600);
		int32_t minH = X::hidpiSize(400);
		/*Cap the minimum to the REACHABLE workspace so the target is always
		  attainable and the clamp cannot re-fire forever. The decoration
		  (title bar/frame) eats into the desktop; and once the outer rect
		  already spans the desktop the window cannot grow at all, so the
		  current workspace is the hard ceiling there. An unreachable minimum
		  would otherwise request a resize from on_resize on every rebuild
		  (recursive resize churn).*/
		int32_t decoH = cw->xinfo->winr.h - cw->xinfo->wsr.h;
		int32_t decoW = cw->xinfo->winr.w - cw->xinfo->wsr.w;
		if(decoH < 0)
			decoH = 0;
		if(decoW < 0)
			decoW = 0;
		if(minW > desk.w - decoW)
			minW = desk.w - decoW;
		if(minH > desk.h - decoH)
			minH = desk.h - decoH;
		if(cw->xinfo->winr.w >= desk.w && minW > cw->xinfo->wsr.w)
			minW = cw->xinfo->wsr.w;
		if(cw->xinfo->winr.h >= desk.h && minH > cw->xinfo->wsr.h)
			minH = cw->xinfo->wsr.h;
		int32_t w = cw->xinfo->wsr.w;
		int32_t h = cw->xinfo->wsr.h;
		if(w >= minW && h >= minH)
			return false;
		if(w < minW)
			w = minW;
		if(h < minH)
			h = minH;
		/*defer the resize to the event loop: resizing here would re-enter
		  xwin_repaint under the paint lock. Record the target; onTimer
		  applies it once.*/
		clampW = w;
		clampH = h;
		clampPending = true;
		return true;
	}

	void onDialoged(XWin* from, int res, void* arg) {
		for(int i=0; i<SETUP_ITEM_NUM; i++) {
			if(panes[i]->handleDialog(from, res, arg))
				return;
		}
	}
public:
	SetupWin(): sidebar(NULL), content(NULL), current(-1), ready(false),
			clampPending(false), clampW(0), clampH(0) {
		for(int i=0; i<SETUP_ITEM_NUM; i++)
			panes[i] = NULL;
	}

	void setPanes(Sidebar* sb, Container* ct,
			Pane* wifi, Pane* eth, Pane* bt, Pane* theme, Pane* display,
			Pane* wm, Pane* term, Pane* xsrv, Pane* launcher) {
		sidebar = sb;
		content = ct;
		panes[0] = wifi;
		panes[1] = eth;
		panes[2] = bt;
		panes[3] = theme;
		panes[4] = display;
		panes[5] = wm;
		panes[6] = term;
		panes[7] = xsrv;
		panes[8] = launcher;
	}

	void selectPane(int index) {
		if(!ready || index < 0 || index >= SETUP_ITEM_NUM || index == current)
			return;
		if(current >= 0) {
			panes[current]->deactivate();
			panes[current]->hide();
		}
		current = index;
		panes[index]->show();
		if(sidebar != NULL && sidebar->getList()->getSelected() != index)
			sidebar->getList()->select(index);
		panes[index]->activate();
		Widget* fw = panes[index]->focusWidget();
		if(fw != NULL && getRoot() != NULL)
			getRoot()->focus(fw);
	}

	void start(int initial) {
		ready = true;
		if(initial < 0 || initial >= SETUP_ITEM_NUM)
			initial = 0;
		selectPane(initial);
	}
};

void SidebarList::onSelect(int32_t index) {
	if(win != NULL)
		win->selectPane(index);
}

int main(int argc, char** argv) {
	int initial = 0;
	if(argc > 1)
		initial = atoi(argv[1]);

	X x;
	SetupWin win;

	RootWidget* root = new RootWidget();
	win.setRoot(root);
	root->setType(Container::HORIZONTAL);
	root->setAlpha(false);

	Sidebar* sidebar = new Sidebar(&win);
	sidebar->fix(X::hidpiSize(192), 0);
	root->add(sidebar);

	Container* content = new Container();
	content->setType(Container::OVERLAP);
	root->add(content);

	ColorDialog* colorDialog = new ColorDialog();
	FontDialog* fontDialog = new FontDialog();
	FileDialog* fileDialog = new FileDialog();

	WifiPane* wifi = new WifiPane();
	EthernetPane* eth = new EthernetPane();
	BtPane* bt = new BtPane();
	ThemePane* theme = new ThemePane(colorDialog, fontDialog);
	DisplayPane* display = new DisplayPane();
	WmPane* wm = new WmPane(colorDialog, fontDialog, fileDialog);
	XtermPane* term = new XtermPane(colorDialog, fontDialog);
	XPane* xsrv = new XPane(fileDialog);
	XlauncherPane* launcher = new XlauncherPane();

	content->add(wifi);
	content->add(eth);
	content->add(bt);
	content->add(theme);
	content->add(display);
	content->add(wm);
	content->add(term);
	content->add(xsrv);
	content->add(launcher);
	/* all panes start hidden; start() reveals exactly the requested one.
	   Leaving wifi visible by default would ghost it under pane 1..7 on
	   the first selectPane() (current<0 skips hiding the old pane). */
	wifi->hide();
	eth->hide();
	bt->hide();
	theme->hide();
	display->hide();
	wm->hide();
	term->hide();
	xsrv->hide();
	launcher->hide();

	win.setPanes(sidebar, content, wifi, eth, bt, theme, display, wm,
			term, xsrv, launcher);
	win.open(&x, -1, -1, -1, X::hidpiSize(780), X::hidpiSize(580),
			"Setup", XWIN_STYLE_NORMAL | XWIN_STYLE_NO_BG_EFFECT);
	win.setTimer(4);
	win.start(initial);

	widgetXRun(&x, &win);

	delete colorDialog;
	delete fontDialog;
	delete fileDialog;
	return 0;
}