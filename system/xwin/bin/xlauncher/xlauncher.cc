#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Image.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/List.h>
#include <x++/X.h>
#include <unistd.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/proto.h>
#include <ewoksys/vfs.h>
#include <ewoksys/session.h>
#include <tinyjson/tinyjson.h>
#include <graph/graph_png.h>
#include <iconbuf/iconbuf.h>
#include <dirent.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>

#include <stdlib.h>

#include <string>
using namespace std;
using namespace Ewok;

typedef struct {
	string app;
	string fname;
	string icon;
	graph_t* iconImg;
	bool pinned;  /*configured in xlauncher.json: stays in the dock forever*/
	bool running; /*a live process matches this entry: show the bottom pill*/
} item_t;

#define ITEM_MAX 128

static int32_t _scr_margin = 0; //gap beyond the frame+shadow band; 0 = shadow flush to the screen edge
static int32_t _scr_pos = 0; //0: bottom, 1: left, 2: right
/*launcher form: floating dock or full-width bottom toolbar*/
#define LAUNCHER_MODE_DOCK 0
#define LAUNCHER_MODE_TOOLBAR 1
static int32_t _mode = LAUNCHER_MODE_DOCK;

/*the dock keeps the WM frame/shadow ring; the bottom toolbar is a
  frameless strip flush with the desktop edges*/
static uint32_t windowStyle(int mode) {
	uint32_t style = XWIN_STYLE_NO_TITLE | XWIN_STYLE_LAUNCHER |
		XWIN_STYLE_NO_RESIZE | XWIN_STYLE_NO_BG_EFFECT;
	if(mode == LAUNCHER_MODE_TOOLBAR)
		style |= XWIN_STYLE_NO_FRAME;
	return style;
}

/*dock placement, shared by main (initial open) and AppList (regrow/shrink
  when running apps join/leave). Seeded once in main after the theme and
  desktop queries.*/
static grect_t _desk = {0, 0, 0, 0};
static int _frameW = 0, _bandR = 0, _bandB = 0;
static uint32_t _itemSize = 64;

/*the WM wraps the workspace in a frame ring plus a right/bottom shadow
  band (XWM::getWinSpace: frameW on every side, shadow extra on
  right/bottom). The shadow fades to transparent at the band's outer
  edge, so a flush winr leaves a visible gap; let the docked edge
  overshoot the screen by the fade's dead half (shadow/2) so visible
  shadow reaches the edge while the frame ring stays fully on screen.
  _scr_margin is an extra gap on top of that (0 = shadow at the edge).*/
static grect_t dockRect(uint32_t view) {
	grect_t wr;
	if(_mode == LAUNCHER_MODE_TOOLBAR) {
		/*bottom toolbar: frameless (NO_FRAME), spans the desktop width so
		  the list lays its items out from the left edge; height follows
		  the item size*/
		wr.x = _scr_margin;
		wr.w = _desk.w - 2*_scr_margin;
		if(wr.w < 1)
			wr.w = 1;
		wr.y = _desk.h - _itemSize - _scr_margin;
		wr.h = _itemSize;
	}
	else if(_scr_pos == 1) {
		wr.x = _scr_margin + _frameW;
		wr.y = (int32_t)(_desk.h-_itemSize*view)/2,
		wr.w = _itemSize;
		wr.h = _itemSize*view;
	}
	else if(_scr_pos == 2) {
		wr.x = _desk.w - _itemSize - _scr_margin - _bandR;
		wr.y = (int32_t)(_desk.h-_itemSize*view)/2,
		wr.w = _itemSize;
		wr.h = _itemSize*view;
	}
	else {
		wr.x = (int32_t)(_desk.w-_itemSize*view)/2;
		wr.y = _desk.h-_itemSize-_scr_margin-_bandB;
		wr.w = _itemSize*view;
		wr.h = _itemSize;
	}
	/*the centered axis must respect the frame margins too; the toolbar
	  has no frame ring or shadow band to stay inside*/
	if(_mode != LAUNCHER_MODE_TOOLBAR) {
		if(wr.x < _frameW)
			wr.x = _frameW;
		if(wr.y < _frameW)
			wr.y = _frameW;
		if(wr.x + wr.w + _bandR > _desk.w)
			wr.x = _desk.w - wr.w - _bandR;
		if(wr.y + wr.h + _bandB > _desk.h)
			wr.y = _desk.h - wr.h - _bandB;
	}
	return wr;
}

static const char* baseName(const char* path) {
	const char* s = strrchr(path, '/');
	return s != NULL ? s+1 : path;
}

/*a live process belongs to a dock entry when the exe path matches, or
  (PATH-launched / regrouped binaries) at least the executable name does*/
static bool sameApp(const char* exe, const char* fname) {
	if(strcmp(exe, fname) == 0)
		return true;
	return strcmp(baseName(exe), baseName(fname)) == 0;
}

/*the session account's home: USER first (/home/$USER, or the account's
  recorded home), then HOME, then root — same resolution as the setup app's
  store, so a root shell's HOME never redirects the user's overlay*/
static const char* userHome(void) {
	static char home[FS_FULL_NAME_MAX];
	const char* user = getenv("USER");
	if(user != NULL && user[0] != 0) {
		session_info_t info;
		if(session_get_by_name(user, &info) == 0 && info.home[0] != 0) {
			memset(home, 0, sizeof(home));
			strncpy(home, info.home, FS_FULL_NAME_MAX-1);
		}
		else
			snprintf(home, FS_FULL_NAME_MAX, "/home/%s", user);
		return home;
	}
	const char* h = getenv("HOME");
	if(h != NULL && h[0] != 0) {
		memset(home, 0, sizeof(home));
		strncpy(home, h, FS_FULL_NAME_MAX-1);
	}
	else
		snprintf(home, FS_FULL_NAME_MAX, "/home/root");
	return home;
}

/*setup's Launcher page stores the dock sizes under ~/.setup; the user
  overlay wins per key over /usr/x/xlauncher/xlauncher.json*/
static json_var_t* loadUserConf(void) {
	char path[FS_FULL_NAME_MAX];
	snprintf(path, FS_FULL_NAME_MAX, "%s/.setup/xlauncher/config.json",
			userHome());
	return json_parse_file(path);
}

static int userInt(json_var_t* user, const char* key, int def) {
	if(user == NULL)
		return def;
	json_var_t* v = json_var_find_var(user, key);
	if(v == NULL)
		return def;
	return json_var_get_int(v);
}

static int clampInt(int v, int mn, int mx) {
	if(v < mn)
		return mn;
	if(v > mx)
		return mx;
	return v;
}

#define ITEM_SIZE_MIN 16
#define ITEM_SIZE_TOOLBAR_MIN 24
#define ITEM_SIZE_MAX 256
#define ICON_SIZE_MIN 8
#define ICON_SIZE_MAX 256

static const char* userStr(json_var_t* user, const char* key, const char* def) {
	if(user == NULL)
		return def;
	json_var_t* v = json_var_find_var(user, key);
	if(v == NULL)
		return def;
	const char* s = json_var_get_str(v);
	return (s != NULL && s[0] != 0) ? s : def;
}

static int parseMode(const char* s) {
	if(s != NULL && strcmp(s, "toolbar") == 0)
		return LAUNCHER_MODE_TOOLBAR;
	return LAUNCHER_MODE_DOCK;
}

static int itemSizeMin(int mode) {
	return (mode == LAUNCHER_MODE_TOOLBAR) ? ITEM_SIZE_TOOLBAR_MIN : ITEM_SIZE_MIN;
}

/*hover label: a tiny borderless alpha window parked outside the dock,
  above (bottom dock) or beside (left/right dock) the hovered item. It is
  opened once, hidden, and only shown while the pointer rests on an item.
  NO_FOCUS|LAZY keeps it out of the focus/mouse-owner paths, SYSTOP keeps
  it over the dock and any app window.*/
class TipRoot: public RootWidget {
public:
	string text;
protected:
	void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_round(g, r.x, r.y, r.w, r.h,
				(int)X::hidpiSize(6), 0xe0202028);
		graph_draw_text_font_align(g, r.x, r.y, r.w, r.h, text.c_str(),
				theme->getFont(), theme->basic.fontSize,
				0xffffffff, FONT_ALIGN_CENTER);
	}
};

class TipWin: public WidgetWin {
	TipRoot* tipRoot;
	bool shown;
public:
	TipWin() {
		tipRoot = new TipRoot();
		tipRoot->setAlpha(true);
		setRoot(tipRoot);
		shown = false;
	}

	void openTip(X* xp) {
		open(xp, -1, 0, 0, X::hidpiSize(16), X::hidpiSize(16), "xlauncher-tip",
				XWIN_STYLE_NO_FRAME | XWIN_STYLE_NO_TITLE | XWIN_STYLE_NO_RESIZE |
				XWIN_STYLE_NO_FOCUS | XWIN_STYLE_LAZY | XWIN_STYLE_SYSTOP |
				XWIN_STYLE_NO_BG_EFFECT | XWIN_STYLE_NO_WS_EFFECT, false);
	}

	void hideTip() {
		if(!shown)
			return;
		shown = false;
		setVisible(false);
	}

	/*item: the hovered dock item's screen rect; the tip hugs its outer edge*/
	void showTip(const string& text, const grect_t& item) {
		if(xwin == NULL)
			return;
		XTheme* theme = getTheme();
		if(theme->getFont() == NULL)
			theme->loadSystem();
		uint32_t tw, th;
		font_text_size(text.c_str(), theme->getFont(), theme->basic.fontSize, &tw, &th);
		int padX = (int)X::hidpiSize(8);
		int padY = (int)X::hidpiSize(4);
		int gap = (int)X::hidpiSize(6);
		int w = (int)tw + padX*2;
		int h = (int)th + padY*2;

		int tx, ty;
		if(_mode == LAUNCHER_MODE_TOOLBAR || _scr_pos == 0) {
			tx = item.x + (item.w - w)/2;
			ty = item.y - gap - h;
		}
		else if(_scr_pos == 1) {
			tx = item.x + item.w + gap;
			ty = item.y + (item.h - h)/2;
		}
		else if(_scr_pos == 2) {
			tx = item.x - gap - w;
			ty = item.y + (item.h - h)/2;
		}
		else {
			tx = item.x + (item.w - w)/2;
			ty = item.y - gap - h;
		}
		/*stay inside the desktop's frame/shadow margins; the frameless
		  toolbar has none*/
		bool toolbar = (_mode == LAUNCHER_MODE_TOOLBAR);
		int fw = toolbar ? 0 : _frameW;
		int bandR = toolbar ? 0 : _bandR;
		int bandB = toolbar ? 0 : _bandB;
		if(tx < fw)
			tx = fw;
		if(ty < fw)
			ty = fw;
		if(tx + w > _desk.w - bandR)
			tx = _desk.w - bandR - w;
		if(ty + h > _desk.h - bandB)
			ty = _desk.h - bandB - h;

		tipRoot->text = text;
		tipRoot->resizeTo(w, h);
		resizeTo(w, h);
		moveTo(tx, ty);
		if(!shown) {
			shown = true;
			setVisible(true);
		}
		else
			repaint();
	}
};

class AppList: public List {
	item_t items[ITEM_MAX];	
	uint32_t iconSize;
	uint32_t dockItemNum;
	/*selection highlight radius: the WM theme's frame corner radius, so the
	  select rounded rect matches the dock window's own rounded corners*/
	uint32_t selRound;
	/*theme the icon paths were resolved against; a theme switch moves
	  /usr/x/themes/<name>/<app>/icon.png, so paths and cached images
	  must be rebuilt when it changes*/
	string themeName;
	/*items[0..pinnedNum-1] come from xlauncher.json; running apps that
	  are not pinned are appended after them and removed on exit*/
	uint32_t pinnedNum;
	uint64_t lastPoll; /*last process-table scan (ms)*/
	TipWin* tip; /*hover label window; owned by main, NULL until wired up*/
	int32_t hoverIndex; /*item the tip currently labels, -1 = none*/
	uint64_t lastPointerCheck; /*last global-pointer poll while hovering (ms)*/

	/*bottom strip reserved for the running pill; the icon itself centers
	  in the full item now that no label is drawn under it*/
	static uint32_t runBand() { return X::hidpiSize(7); }

	string getIconFname(const char* appName, const char* file) {
		//try theme icon first
		char fname[FS_FULL_NAME_MAX+1] = {0};
		x_get_theme_fname(X_THEME_ROOT, appName, "icon.png", fname, FS_FULL_NAME_MAX);
		string ret = fname;
		if(access(ret.c_str(), R_OK) == 0)
			return ret;

		/*icon lives in the executable's own app dir, so grouped entries
		  like /apps/utils/xcores/xcores resolve utils/xcores/res/icon.png*/
		ret = file;
		size_t pos = ret.find_last_of('/');
		if(pos == string::npos)
			ret = string("/apps/") + appName;
		else
			ret = ret.substr(0, pos);
		ret += "/res/icon.png";
		return ret;
	}

	void clearItem() {
		for(int i=0; i<ITEM_MAX; i++) {
			if(items[i].iconImg != NULL) {
				graph_free(items[i].iconImg);
				items[i].iconImg = NULL;
			}
		}
	}
 
	void drawIcon(graph_t* g, int at, XTheme* theme, int x, int y, int w, int h) {
		item_t* item = &items[at];
		const char* icon = item->icon.c_str();
		int icon_size = iconSize < w ? iconSize : w;
		graph_t* img = item->iconImg;
		if(img == NULL) {
			/* get_icon: smooth area-average downscale + /tmp cache, same
			   path as xapps; raw graph_scalef aliases on small icons */
			img = get_icon(icon, icon_size);
			if(img == NULL)
				return;
			item->iconImg = img;
		}

		int dx = (w - img->w)/2;
		int dy = (h - img->h)/2;
		if(at == itemSelected)
			dy -= 4;
		graph_blt_alpha(img, 0, 0, img->w, img->h,
				g, x+dx, y+dy, img->w, img->h, 0xff);
	}

	/*screen rect of item `index`, mirroring List::onRepaint's layout so the
	  tip anchors to exactly what is drawn (scroll offset included)*/
	grect_t itemRect(int32_t index) {
		gpos_t sp = getScreenPos();
		int32_t i = index - itemStart;
		grect_t r;
		if(defaultScrollType == Scrollable::SCROLL_TYPE_H) {
			r.x = sp.x + i*(int32_t)itemSize - pixelOffset + itemMargin;
			r.y = sp.y + itemMargin;
			r.w = itemSize - itemMargin*2;
			r.h = area.h - itemMargin*2;
		}
		else {
			r.x = sp.x + itemMargin;
			r.y = sp.y + i*(int32_t)itemSize - pixelOffset + itemMargin;
			r.w = area.w - itemMargin*2;
			r.h = itemSize - itemMargin*2;
		}
		return r;
	}

	int32_t indexAt(int32_t screenX, int32_t screenY) {
		if(itemSize == 0)
			return -1;
		gpos_t ipos = getInsidePos(screenX, screenY);
		if(ipos.x < 0 || ipos.y < 0 ||
				ipos.x >= (int32_t)area.w || ipos.y >= (int32_t)area.h)
			return -1;
		int32_t sel;
		if(defaultScrollType == Scrollable::SCROLL_TYPE_H)
			sel = (ipos.x + pixelOffset) / itemSize + itemStart;
		else
			sel = (ipos.y + pixelOffset) / itemSize + itemStart;
		if(sel < 0 || sel >= (int32_t)itemNum)
			return -1;
		return sel;
	}

	void updateHover(int32_t screenX, int32_t screenY) {
		if(tip == NULL)
			return;
		int32_t index = indexAt(screenX, screenY);
		if(index == hoverIndex)
			return;
		hoverIndex = index;
		if(index < 0) {
			tip->hideTip();
			return;
		}
		tip->showTip(items[index].app, itemRect(index));
	}

	void clearHover() {
		hoverIndex = -1;
		if(tip != NULL)
			tip->hideTip();
	}

	/*running marker: a small accent capsule centered in the reserved
	  bottom band, over a faint wider halo so it reads on busy backdrops*/
	void drawRunning(graph_t* g, XTheme* theme, const grect_t& r) {
		int band = (int)runBand();
		int ph = (int)X::hidpiSize(3);
		if(ph < 2)
			ph = 2;
		int pw = (int)X::hidpiSize(12);
		if(pw < 6)
			pw = 6;
		int px = r.x + (r.w - pw)/2;
		int py = r.y + r.h - band + (band - ph)/2;

		uint32_t accent = theme->basic.titleBGColor & 0x00ffffff;
		int hw = pw + (int)X::hidpiSize(8);
		int hh = ph + (int)X::hidpiSize(2);
		if(hh > band)
			hh = band;
		graph_fill_round(g, px - (hw - pw)/2, py - (hh - ph)/2,
				hw, hh, hh/2, accent | 0x33000000);
		graph_fill_round(g, px, py, pw, ph, ph/2, accent | 0xff000000);
	}

	bool loadApps(json_var_t* var) {
		if(var == NULL) {
			return false;
		}

		json_var_t* apps = json_get_obj(var, "apps");
		if(apps == NULL) {
			return false;
		}
		
		int sz = json_var_array_size(apps);
		for(int i=0;i <sz && i <ITEM_MAX; i++) {
			json_var_t* app = json_var_array_get_var(apps, i);
			if(app == NULL)
				continue;

			const char* name = json_get_str(app, "name");
			const char* file = json_get_str(app, "file");

			items[i].app = name;
			items[i].fname = file;
			items[i].icon = getIconFname(name, file);
			items[i].pinned = true;
			items[i].running = false;
		}
		pinnedNum = sz < ITEM_MAX ? sz : ITEM_MAX;
		setItemNum(sz);
		
		if(dockItemNum == 0)
			setItemNumInView(sz);
		else
			setItemNumInView(dockItemNum);
		return true;
	}

protected:
	void onResize() {
		uint32_t size = (defaultScrollType == Scrollable::SCROLL_TYPE_H) ? area.w : area.h;
		if(_itemSize > 0 && size > 0) {
			/*keep the configured cell size: the full-width toolbar window
			  must lay items out at _itemSize from the left edge instead of
			  stretching area/itemNumInView across the whole desktop*/
			itemSize = _itemSize;
			fixedItemSize = true;
		}
		List::onResize();
	}

	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		//graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
		/*live theme switch: the server flags update_theme and the window
		  theme is reloaded before this repaint, so a name change here means
		  the icon pack moved. Re-resolve every path (get_icon's /tmp cache
		  is keyed by path+size) and drop the cached images; drawIcon then
		  lazily loads the new theme's icons.*/
		if(themeName != theme->basic.name) {
			themeName = theme->basic.name;
			clearItem();
			for(int i=0; i<itemNum; i++)
				items[i].icon = getIconFname(items[i].app.c_str(), items[i].fname.c_str());
		}
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index >= itemNum)
			return;
		if(index == itemSelected)
			graph_fill_round(g, r.x, r.y, r.w, r.h, (int)selRound, theme->basic.selectBGColor);

		drawIcon(g, index, theme, r.x , r.y, r.w, r.h);
		if(items[index].running)
			drawRunning(g, theme, r);
	}

	void onEnter(int index) {
		x_exec(items[index].fname.c_str());
	}

	bool onMouse(xevent_t* ev) {
		bool ret = ListBase::onMouse(ev);
		if(tip == NULL)
			return ret;
		if(ev->state == MOUSE_STATE_MOVE) {
			if(ev->value.mouse.button == MOUSE_BUTTON_SCROLL_UP ||
					ev->value.mouse.button == MOUSE_BUTTON_SCROLL_DOWN ||
					ev->value.mouse.button == MOUSE_BUTTON_SCROLL_LEFT ||
					ev->value.mouse.button == MOUSE_BUTTON_SCROLL_RIGHT) {
				/*items slid under the pointer: relabel the new one*/
				clearHover();
			}
			updateHover(ev->value.mouse.x, ev->value.mouse.y);
		}
		else if(ev->state == MOUSE_STATE_DOWN || ev->state == MOUSE_STATE_CLICK ||
				ev->state == MOUSE_STATE_DOUBLE_CLICK || ev->state == MOUSE_STATE_DRAG) {
			clearHover();
		}
		return ret;
	}

	/*setup's Launcher page writes ~/.setup/xlauncher/config.json; poll it
	  so size changes resize the live dock without restarting it*/
	void reloadUserConf() {
		json_var_t* user = loadUserConf();
		if(user == NULL)
			return;
		const char* modeStr = userStr(user, "mode", NULL);
		int itemLg = userInt(user, "item_size", -1);
		int iconLg = userInt(user, "icon_size", -1);
		int newMode = modeStr != NULL ? parseMode(modeStr) : _mode;
		json_var_unref(user);

		bool changed = false;
		bool modeChanged = (newMode != _mode);
		if(modeChanged) {
			_mode = newMode;
			/*restyle the live window: dock keeps its frame, toolbar
			  drops the frame ring and shadow*/
			WidgetWin* win = getWin();
			if(win != NULL && win->getCWin() != NULL &&
					win->getCWin()->xinfo != NULL)
				win->getCWin()->xinfo->style = windowStyle(_mode);
			changed = true;
		}
		int minLg = itemSizeMin(_mode);
		uint32_t newItem = itemLg >= 0 ?
			X::hidpiSize(clampInt(itemLg, minLg, ITEM_SIZE_MAX)) : 0;
		if(newItem == 0 && modeChanged &&
						_itemSize < (uint32_t)X::hidpiSize(minLg))
			newItem = X::hidpiSize(minLg);
		uint32_t newIcon = iconLg >= 0 ?
			X::hidpiSize(clampInt(iconLg, ICON_SIZE_MIN, ICON_SIZE_MAX)) : 0;

		if(newIcon > 0 && newIcon != iconSize) {
			iconSize = newIcon;
			/*cached icon images are sized: drop them so drawIcon
			  re-fetches at the new size*/
			clearItem();
			changed = true;
		}
		if(newItem > 0 && newItem != _itemSize) {
			_itemSize = newItem;
			setItemSize(newItem);
			changed = true;
		}
		if(!changed)
			return;

		uint8_t wantScroll = (_mode == LAUNCHER_MODE_TOOLBAR ||
				_scr_pos == 0) ? Scrollable::SCROLL_TYPE_H : Scrollable::SCROLL_TYPE_V;
		if(defaultScrollType != wantScroll)
			setDefaultScrollType(wantScroll);
		clearHover();
		fitWindow();
		update();
	}

	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		uint64_t now = kernel_tic_ms(0);
		/*no mouse-leave event is delivered: while a tip is up, poll the
		  global pointer so the tip hides when the cursor leaves the dock*/
		if(hoverIndex >= 0 && (now - lastPointerCheck) >= 80) {
			lastPointerCheck = now;
			proto_t out;
			PF->init(&out);
			if(dev_cntl("/dev/x", X_DCNTL_GET_POINTER, NULL, &out) == 0 &&
					proto_read_int(&out) == 1) {
				int32_t px = proto_read_int(&out);
				int32_t py = proto_read_int(&out);
				updateHover(px, py);
			}
			PF->clear(&out);
		}
		if((now - lastPoll) < 500)
			return;
		lastPoll = now;
		reloadUserConf();
		refreshRunning();
	}

	/*grow/shrink the dock window to the item count (view capped by the
	  screen along the dock axis; a configured item_num keeps the dock
	  fixed and overflow scrolls). Same layout pass main uses at open.*/
	void fitWindow() {
		if(_itemSize == 0)
			return;

		bool toolbar = (_mode == LAUNCHER_MODE_TOOLBAR);
		bool horiz = toolbar || (_scr_pos == 0);
		uint32_t view = itemNum;
		if(dockItemNum > 0)
			view = dockItemNum;
		uint32_t axis;
		if(toolbar) {
			int32_t w = _desk.w - 2*_scr_margin;
			axis = w > 0 ? (uint32_t)w : 1;
		}
		else
			axis = horiz ?
				(uint32_t)(_desk.w - _frameW - _bandR) :
				(uint32_t)(_desk.h - _frameW - _bandB);
		uint32_t maxView = axis / _itemSize;
		if(maxView == 0)
			maxView = 1;
		if(view > maxView)
			view = maxView;
		if(view == 0)
			view = 1;
		itemNumInView = view;

		WidgetWin* win = getWin();
		if(win == NULL)
			return;
		grect_t wr = dockRect(view);
		if(win->getRoot() != NULL)
			win->getRoot()->resizeTo(wr.w, wr.h);
		win->resizeTo(wr.w, wr.h);
		win->moveTo(wr.x, wr.y);
	}

public:
	AppList() {
		dockItemNum = 0;
		iconSize = 32;
		selRound = 12;
		pinnedNum = 0;
		lastPoll = 0;
		tip = NULL;
		hoverIndex = -1;
		lastPointerCheck = 0;
		for(int i=0; i<ITEM_MAX; i++)
			memset(&items[i], 0, sizeof(item_t));
	}

	~AppList() {
		clearItem();
	}

	bool loadConfig(const X& x) {
		/*the WM cuts the dock frame corners with the theme's round radius;
		  mirror it on the selection highlight (IPC once, not per repaint)*/
		xwm_theme_t wt;
		if(x_get_xwm_theme(&wt) == 0)
			selRound = wt.round;

		/*seed the theme the icons below are resolved against, so the first
		  repaint does not re-resolve them (drawBG watches for changes)*/
		x_theme_t t;
		if(x_get_theme(&t) == 0)
			themeName = t.name;

		int sz = 0;
		json_var_t* var = NULL;
		char* str = (char*)vfs_readfile("/usr/x/xlauncher/xlauncher.json", &sz);
		if(str == NULL) {
			return false;
		}
		str[sz] = 0;
		var = json_parse_str(str);
		free(str);
		if(var == NULL)
			return false;

		dockItemNum = json_get_int_def(var, "item_num", 0);

		loadApps(var);

		const char* modeStr = json_get_str_def(var, "mode", "dock");
		int itemSz = json_get_int_def(var, "item_size", 64);
		int iconSz = json_get_int_def(var, "icon_size", 32);
		json_var_t* user = loadUserConf();
		if(user != NULL) {
			modeStr = userStr(user, "mode", modeStr);
			itemSz = userInt(user, "item_size", itemSz);
			iconSz = userInt(user, "icon_size", iconSz);
		}
		_mode = parseMode(modeStr);
		if(user != NULL)
			json_var_unref(user);
		itemSize = X::hidpiSize(clampInt(itemSz, itemSizeMin(_mode), ITEM_SIZE_MAX));
		iconSize = X::hidpiSize(clampInt(iconSz, ICON_SIZE_MIN, ICON_SIZE_MAX));

		json_var_unref(var);
		return true;
	}

	void setIconSize(uint32_t size) {
		iconSize = size;
		onResize();
		update();
	}

	void setTipWin(TipWin* t) {
		tip = t;
	}

	/*scan the process table: pinned entries light their running pill,
	  unpinned GUI apps (exe under /apps/, the app-bundle convention) are
	  appended while alive and dropped on exit. Pinned entries are never
	  removed, only their pill is cleared.*/
	void refreshRunning() {
		int num = syscall0(SYS_GET_PROCS_NUM);
		if(num <= 0)
			return;
		procinfo_t* procs = (procinfo_t*)malloc(sizeof(procinfo_t)*num);
		if(procs == NULL)
			return;
		int got = syscall2(SYS_GET_PROCS, (ewokos_addr_t)num, (ewokos_addr_t)procs);
		if(got < 0) {
			free(procs);
			return;
		}
		num = got;

		bool run[ITEM_MAX] = {0};
		string dyn[ITEM_MAX];
		int dynNum = 0;
		int self = getpid();

		for(int i=0; i<num; i++) {
			procinfo_t* p = &procs[i];
			if(p->type != TASK_TYPE_PROC ||
					p->state == UNUSED || p->state == ZOMBIE ||
					p->pid == self)
				continue;

			/*procinfo.cmd carries the exec command line; the exe path is
			  its first token*/
			char exe[FS_FULL_NAME_MAX+1];
			int j = 0;
			while(p->cmd[j] != 0 && p->cmd[j] != ' ' && p->cmd[j] != '\t' &&
					j < FS_FULL_NAME_MAX) {
				exe[j] = p->cmd[j];
				j++;
			}
			exe[j] = 0;
			if(exe[0] != '/')
				continue;

			bool matched = false;
			for(int k=0; k<(int)pinnedNum; k++) {
				if(sameApp(exe, items[k].fname.c_str())) {
					run[k] = true;
					matched = true;
				}
			}
			if(!matched && strncmp(exe, "/apps/", 6) == 0) {
				bool dup = false;
				for(int k=0; k<dynNum; k++) {
					if(dyn[k] == exe) {
						dup = true;
						break;
					}
				}
				if(!dup && dynNum < ITEM_MAX)
					dyn[dynNum++] = exe;
			}
		}
		free(procs);

		bool changed = false;
		for(int k=0; k<(int)pinnedNum; k++) {
			if(items[k].running != run[k]) {
				items[k].running = run[k];
				changed = true;
			}
		}

		/*compact the dynamic tail, dropping entries whose app exited*/
		int n = (int)pinnedNum;
		for(int i=(int)pinnedNum; i<(int)itemNum; i++) {
			bool alive = false;
			for(int k=0; k<dynNum; k++) {
				if(dyn[k] == items[i].fname) {
					alive = true;
					break;
				}
			}
			if(alive) {
				if(n != i)
					items[n] = items[i];
				n++;
			}
			else {
				if(items[i].iconImg != NULL)
					graph_free(items[i].iconImg);
				changed = true;
			}
		}
		for(int i=n; i<(int)itemNum; i++) {
			items[i].app = "";
			items[i].fname = "";
			items[i].icon = "";
			items[i].iconImg = NULL;
			items[i].pinned = false;
			items[i].running = false;
		}
		if(n != (int)itemNum) {
			itemNum = n;
			changed = true;
		}

		/*append newly seen apps after the pinned block and the survivors*/
		for(int k=0; k<dynNum && itemNum < ITEM_MAX; k++) {
			bool exists = false;
			for(int i=(int)pinnedNum; i<(int)itemNum; i++) {
				if(items[i].fname == dyn[k]) {
					exists = true;
					break;
				}
			}
			if(exists)
				continue;
			item_t* it = &items[itemNum];
			it->fname = dyn[k];
			it->app = baseName(dyn[k].c_str());
			it->icon = getIconFname(it->app.c_str(), it->fname.c_str());
			it->iconImg = NULL;
			it->pinned = false;
			it->running = true;
			itemNum++;
			changed = true;
		}

		if(!changed)
			return;

		/*items/geometry shifted: drop any stale tip before the relayout*/
		clearHover();
		if(itemNum > 0 && itemSelected >= (int32_t)itemNum)
			itemSelected = itemNum - 1;
		setItemNum(itemNum);
		fitWindow();
		int32_t maxStart = (int32_t)itemNum - (int32_t)itemNumInView;
		if(maxStart < 0)
			maxStart = 0;
		if(itemStart > maxStart) {
			itemStart = maxStart;
			pixelOffset = 0;
		}
		update();
	}
};

static int doargs(int argc, char* argv[]) {
	int c = 0;
	while (c != -1) {
		c = getopt (argc, argv, "lrm:");
		if(c == -1)
			break;

		switch (c) {
		case 'm':
			_scr_margin = atoi(optarg);
			break;
		case 'l':
			_scr_pos = 1;
			break;
		case 'r':
			_scr_pos = 2;
			break;
		case '?':
			return -1;
		default:
			c = -1;
			break;
		}
	}
	return optind;
}

int main(int argc, char** argv) {
	int ret = doargs(argc, argv);
	if(ret < 0) {
		printf("Usage: %s [-m margin] [-l|r]\n", argv[0]);
		return -1;
	}

	X x;
	WidgetWin win;
	RootWidget* root = new RootWidget();
	root->setAlpha(true);
	win.setRoot(root);
	root->setType(Container::HORIZONTAL);
	

	AppList* apps = new AppList();
	apps->loadConfig(x);
	root->add(apps);
	root->focus(apps);

	grect_t desk;
	x.getDesktopSpace(desk, 0);

	/*the WM wraps the workspace in a frame ring plus a right/bottom shadow
	  band; dockRect seeds from these live theme metrics (see above)*/
	xwm_theme_t wt;
	int frameW = 0, shadow = 0;
	if(x_get_xwm_theme(&wt) == 0) {
		frameW = (int)wt.frameW;
		shadow = (int)wt.shadow;
	}
	int fade = shadow/2;
	int bandR = frameW + shadow - fade;
	int bandB = frameW + shadow - fade;

	_desk = desk;
	_frameW = frameW;
	_bandR = bandR;
	_bandB = bandB;
	/*capture the configured item size BEFORE switching the scroll axis:
	  setDefaultScrollType -> onResize -> setItemNumInView re-derives
	  itemSize from the widget area, which is still 0 pre-open and would
	  zero it (a 0x0 dockRect then makes XWin::open auto-size/random-place
	  the window). fitWindow/dockRect run off _itemSize, and the first
	  real layout after open restores the list's own itemSize.*/
	_itemSize = apps->getItemSize();
	if(_itemSize == 0)
		_itemSize = X::hidpiSize(64);
	if(_mode == LAUNCHER_MODE_TOOLBAR || _scr_pos == 0)
		apps->setDefaultScrollType(Scrollable::SCROLL_TYPE_H);

	/*initial process scan: apps already running at boot light their pill
	  (and join the dock) before the window is sized and opened*/
	apps->refreshRunning();

	uint32_t itemNum = apps->getItemNumInView();
	grect_t wr = dockRect(itemNum);

	win.open(&x, -1, wr, "xlauncher", windowStyle(_mode));
				//XWIN_STYLE_NO_TITLE | XWIN_STYLE_LAUNCHER | XWIN_STYLE_SYSBOTTOM  | XWIN_STYLE_NO_BG_EFFECT);

	/*hover label window: opened after the dock so the dock stays main_win*/
	TipWin tip;
	tip.openTip(&x);
	apps->setTipWin(&tip);

	widgetXRun(&x, &win);
	return 0;
}
