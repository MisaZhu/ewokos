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
} item_t;

#define ITEM_MAX 128
#include "Dock.h"

class AppList: public List {
	item_t items[ITEM_MAX];	
	uint32_t iconSize;
	static const uint32_t titleMargin = 4;
	uint32_t dockItemNum;
	/*selection highlight radius: the WM theme's frame corner radius, so the
	  select rounded rect matches the dock window's own rounded corners*/
	uint32_t selRound;
	/*theme the icon paths were resolved against; a theme switch moves
	  /usr/x/themes/<name>/<app>/icon.png, so paths and cached images
	  must be rebuilt when it changes*/
	string themeName;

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
		int dy = (h - (int)(iconSize + titleMargin + theme->basic.fontSize)) / 2;
		if(at == itemSelected)
			dy -= 4;
		graph_blt_alpha(img, 0, 0, img->w, img->h,
				g, x+dx, y+dy, img->w, img->h, 0xff);
	}

	void drawTitle(graph_t* g, int at, XTheme* theme, int x, int y, int w, int h) {
		const char* title = items[at].app.c_str();
		uint32_t tw, th;
		font_text_size(title, theme->getFont(), theme->basic.fontSize, &tw, &th);
		x += (w - (int32_t)tw)/2;
		y += (h - (int)(iconSize + titleMargin + (int32_t)th)) /2 +
				iconSize + titleMargin;

		graph_draw_text_font(g, x, y, title, theme->getFont(), theme->basic.fontSize, theme->basic.fgColor);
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
		}
		setItemNum(sz);
		
		if(dockItemNum == 0)
			setItemNumInView(sz);
		else
			setItemNumInView(dockItemNum);
		return true;
	}

protected:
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
		drawTitle(g, index, theme, r.x , r.y, r.w, r.h);
	}

	void onEnter(int index) {
		x_exec(items[index].fname.c_str());
	}

public:
	AppList() {
		dockItemNum = 0;
		iconSize = 32;
		selRound = 12;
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

		itemSize = X::hidpiSize(json_get_int_def(var, "item_size", 64));
		iconSize = X::hidpiSize(json_get_int_def(var, "icon_size", 32));

		json_var_unref(var);
		return true;
	}

	void setIconSize(uint32_t size) {
		iconSize = size;
		onResize();
		update();
	}
};

static int32_t _scr_margin = 0; //gap beyond the frame+shadow band; 0 = shadow flush to the screen edge
static int32_t _scr_pos = 0; //0: bottom, 1: left, 2: right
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
	x_theme_t theme;
	if(!_scr_pos && x_get_theme(&theme)==0 && !strcmp(theme.name,"misawm")) {
		Dock dock;
		if(dock.launch(x,_scr_margin)) return 0;
	}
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

	uint32_t itemSize = apps->getItemSize();
	uint32_t itemNum = apps->getItemNumInView();

	/*the WM wraps the workspace in a frame ring plus a right/bottom shadow
	  band (XWM::getWinSpace: frameW on every side, shadow extra on
	  right/bottom). The shadow fades to transparent at the band's outer
	  edge, so a flush winr leaves a visible gap; let the docked edge
	  overshoot the screen by the fade's dead half (shadow/2) so visible
	  shadow reaches the edge while the frame ring stays fully on screen.
	  _scr_margin is an extra gap on top of that (0 = shadow at the edge).*/
	xwm_theme_t wt;
	int frameW = 0, shadow = 0;
	if(x_get_xwm_theme(&wt) == 0) {
		frameW = (int)wt.frameW;
		shadow = (int)wt.shadow;
	}
	int fade = shadow/2;
	int bandR = frameW + shadow - fade;
	int bandB = frameW + shadow - fade;

	grect_t wr;
	if(_scr_pos == 1) {
		wr.x = _scr_margin + frameW;
		wr.y = (int32_t)(desk.h-itemSize*itemNum)/2,
		wr.w = itemSize;
		wr.h = itemSize*itemNum;
	}
	else if(_scr_pos == 2) {
		wr.x = desk.w - itemSize - _scr_margin - bandR;
		wr.y = (int32_t)(desk.h-itemSize*itemNum)/2,
		wr.w = itemSize;
		wr.h = itemSize*itemNum;
	}
	else {
		wr.x = (int32_t)(desk.w-itemSize*itemNum)/2;
		wr.y = desk.h-itemSize-_scr_margin-bandB;
		wr.w = itemSize*itemNum;
		wr.h = itemSize;
		apps->setDefaultScrollType(Scrollable::SCROLL_TYPE_H);
	}
	/*the centered axis must respect the frame margins too*/
	if(wr.x < frameW)
		wr.x = frameW;
	if(wr.y < frameW)
		wr.y = frameW;
	if(wr.x + wr.w + bandR > desk.w)
		wr.x = desk.w - wr.w - bandR;
	if(wr.y + wr.h + bandB > desk.h)
		wr.y = desk.h - wr.h - bandB;

	win.open(&x, -1, wr, "xlauncher",
				XWIN_STYLE_NO_TITLE | XWIN_STYLE_LAUNCHER | XWIN_STYLE_NO_RESIZE | XWIN_STYLE_NO_BG_EFFECT);
				//XWIN_STYLE_NO_TITLE | XWIN_STYLE_LAUNCHER | XWIN_STYLE_SYSBOTTOM  | XWIN_STYLE_NO_BG_EFFECT);
	widgetXRun(&x, &win);
	return 0;
}
