/* setup: macOS System Settings style preferences app.
   Left sidebar picks a page; the right side hosts Wi-Fi, Bluetooth,
   Appearance (xtheme), Window Manager (xwm theme), Terminal (xterm)
   and X Server (x.json config) panes. */
#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/List.h>
#include <Widget/Blank.h>
#include <WidgetEx/ColorDialog.h>
#include <WidgetEx/FontDialog.h>
#include <WidgetEx/FileDialog.h>

#include <x++/X.h>
#include <stdlib.h>

#include "SetupUI.h"
#include "WifiPane.h"
#include "BtPane.h"
#include "ThemePane.h"
#include "WmPane.h"
#include "XtermPane.h"
#include "XPane.h"

using namespace Ewok;

static const char* itemLabels[6] = {
	"Wi-Fi", "Bluetooth", "Appearance", "Window Manager", "Terminal", "X Server"
};

class SetupWin;

/* ---------------- sidebar ---------------- */

class SidebarList: public List {
	SetupWin* win;
protected:
	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, sideBG(theme));
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index < 0 || index >= 6)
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
		setItemSize(X::hidpiSize(36));
		setItemNum(6);
	}
};

class Sidebar: public Container {
	SidebarList* list;
protected:
	void onLayout() {
		if(list == NULL)
			return;
		list->setArea(0, X::hidpiSize(84), area.w,
				6*X::hidpiSize(36) + X::hidpiSize(8));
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

		/* profile-style header: gear avatar + machine name */
		int32_t ar = X::hidpiSize(20);
		int32_t cx = r.x + X::hidpiSize(16) + ar;
		int32_t cy = r.y + X::hidpiSize(16) + ar;
		graph_fill_circle(g, cx, cy, ar, 0xff8e8e93);
		graph_semi_fill_round(g, cx - ar, cy - ar, 2*ar, ar,
				argb(0x22, 0xff, 0xff, 0xff), true);
		drawGearGlyph(g, cx, cy, ar*2, 0xffffffff);
		int32_t tx = cx + ar + X::hidpiSize(10);
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(18), "EwokOS",
				theme->getFont(), theme->basic.fontSize + X::hidpiSize(2),
				sideInk(theme));
		graph_draw_text_font(g, tx, r.y + X::hidpiSize(18) +
				theme->basic.fontSize + X::hidpiSize(4), "System Setup",
				theme->getFont(), theme->basic.fontSize, sideSub(theme));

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
	Pane* panes[6];
	int current;
	bool ready;
protected:
	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		if(ready && current >= 0)
			panes[current]->poll(timerFPS, timerSteps);
	}

	void onResize(void) {
		/*clamp before any painting: libx repaints right after on_resize,
		  so an undersized geometry must never reach a paint pass*/
		if(clampMinSize())
			return;
		WidgetWin::onResize();
	}

	/*the pane layout needs room to unfold: never let the window shrink
	  below 600x400 logical pixels. Returns true when it resized (and
	  already repainted) at the minimum. The minimum is capped by the
	  desktop space so the target is always reachable: an unreachable
	  target would re-fire from the paint-context on_resize (painting
	  lock held) where a resize round-trip self-deadlocks. Maximized
	  windows are exempt, the screen itself may be smaller on tiny
	  devices.*/
	bool clampMinSize() {
		xwin_t* cw = getCWin();
		if(cw->xinfo->state == XWIN_STATE_MAX)
			return false;
		grect_t desk;
		if(x_get_desktop_space(getDisplayIndex(), &desk) != 0)
			return false;
		int32_t minW = X::hidpiSize(600);
		int32_t minH = X::hidpiSize(400);
		if(minW > desk.w)
			minW = desk.w;
		if(minH > desk.h)
			minH = desk.h;
		int32_t w = cw->xinfo->wsr.w;
		int32_t h = cw->xinfo->wsr.h;
		if(w >= minW && h >= minH)
			return false;
		if(w < minW)
			w = minW;
		if(h < minH)
			h = minH;
		/*lay out at the target first so the resize repaint shows the
		  final layout instead of a stale one clipped into the new canvas*/
		if(getRoot() != NULL)
			getRoot()->resizeTo(w, h);
		resizeTo(w, h);
		return true;
	}

	void onDialoged(XWin* from, int res, void* arg) {
		for(int i=0; i<6; i++) {
			if(panes[i]->handleDialog(from, res, arg))
				return;
		}
	}
public:
	SetupWin(): sidebar(NULL), content(NULL), current(-1), ready(false) {
		for(int i=0; i<6; i++)
			panes[i] = NULL;
	}

	void setPanes(Sidebar* sb, Container* ct,
			Pane* wifi, Pane* bt, Pane* theme, Pane* wm, Pane* term, Pane* xsrv) {
		sidebar = sb;
		content = ct;
		panes[0] = wifi;
		panes[1] = bt;
		panes[2] = theme;
		panes[3] = wm;
		panes[4] = term;
		panes[5] = xsrv;
	}

	void selectPane(int index) {
		if(!ready || index < 0 || index >= 6 || index == current)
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
		if(initial < 0 || initial >= 6)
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
	BtPane* bt = new BtPane();
	ThemePane* theme = new ThemePane(colorDialog, fontDialog);
	WmPane* wm = new WmPane(colorDialog, fontDialog, fileDialog);
	XtermPane* term = new XtermPane(colorDialog, fontDialog);
	XPane* xsrv = new XPane(fileDialog);

	content->add(wifi);
	content->add(bt);
	content->add(theme);
	content->add(wm);
	content->add(term);
	content->add(xsrv);
	/* all panes start hidden; start() reveals exactly the requested one.
	   Leaving wifi visible by default would ghost it under pane 1..5 on
	   the first selectPane() (current<0 skips hiding the old pane). */
	wifi->hide();
	bt->hide();
	theme->hide();
	wm->hide();
	term->hide();
	xsrv->hide();

	win.setPanes(sidebar, content, wifi, bt, theme, wm, term, xsrv);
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