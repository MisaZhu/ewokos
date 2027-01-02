#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <Widget/Image.h>
#include <Widget/Label.h>
#include <Widget/LabelButton.h>
#include <Widget/Grid.h>
#include <Widget/Scroller.h>
#include <x++/X.h>
#include <unistd.h>
#include <ewoksys/basic_math.h>
#include <ewoksys/keydef.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/proc.h>
#include <graph/graph_png.h>
#include <iconbuf/iconbuf.h>
#include <tinyjson/tinyjson.h>
#include <dirent.h>

#include <getopt.h>

#include <string>
using namespace std;
using namespace Ewok;

typedef struct {
	string app;
	string fname;
	string icon;
	graph_t* iconImg;
	bool isDir; /*folder entry (app group or ".."), fname is a directory*/
	bool isNsh; /*NSH app package, fname is the package dir, run via nshrt*/
} item_t;

#define ITEM_MAX 128
#define LOAD_BUDGET_MS 50 /*time budget per timer tick for progressive loading*/
static bool _launcher = false;

/*NSH app packages are marked by package.json and/or a precompiled .nshb
  bundle instead of a native executable; launchable ones run directly via
  nshrt, library/skill-only packages (like shared) stay hidden*/
static bool isNshPackage(const string& path) {
	DIR* d = opendir(path.c_str());
	if(d == NULL)
		return false;
	bool found = false;
	struct dirent* e;
	while((e = readdir(d)) != NULL) {
		if(strcmp(e->d_name, "package.json") == 0) {
			found = true;
			break;
		}
		const char* dot = strrchr(e->d_name, '.');
		if(dot != NULL && strcmp(dot, ".nshb") == 0) {
			found = true;
			break;
		}
	}
	closedir(d);
	return found;
}

/*a NSH package is launchable when package.json declares an "app" entity
  or a standalone widget (same rule as the NSH desktop); a bare .nshb
  bundle without a manifest is launchable too*/
static bool isNshApp(const string& path) {
	string manifest = path + "/package.json";
	if(access(manifest.c_str(), R_OK) != 0)
		return isNshPackage(path);

	json_var_t* pkg = json_parse_file(manifest.c_str());
	if(pkg == NULL)
		return false;
	bool launchable = false;
	json_var_t* entities = json_get_obj(pkg, "entities");
	if(entities != NULL) {
		uint32_t num = json_var_array_size(entities);
		for(uint32_t i=0; i<num; i++) {
			json_var_t* ent = json_var_array_get_var(entities, i);
			const char* type = json_get_str(ent, "type");
			if(type == NULL)
				continue;
			if(strcmp(type, "app") == 0 ||
					(strcmp(type, "widget") == 0 && json_get_bool_def(ent, "standalone", false))) {
				launchable = true;
				break;
			}
		}
	}
	json_var_unref(pkg);
	return launchable;
}

class AppGrid: public Grid {
	item_t items[ITEM_MAX];	
	static const uint32_t titleMargin = 8;
	uint32_t iconSize;
	DIR* dirp; /*directory handle for progressive loading*/
	int loadCount; /*number of apps loaded so far*/
	string cwd; /*current apps directory, "/apps" at top level*/

	string getIconFname(const char* appName) {
		//try theme icon first
		char fname[FS_FULL_NAME_MAX+1] = {0};
		x_get_theme_fname(X_THEME_ROOT, appName, "icon.png", fname, FS_FULL_NAME_MAX);
		string ret = fname;
		if(access(ret.c_str(), R_OK) == 0)
			return ret;

		ret = cwd + "/";
		ret = ret + appName + "/res/icon.png";
		return ret;
	}

	string getFolderIconFname() {
		//try theme icon first
		char fname[FS_FULL_NAME_MAX+1] = {0};
		x_get_theme_fname(X_THEME_ROOT, "xapps", "icons/folder.png", fname, FS_FULL_NAME_MAX);
		string ret = fname;
		if(access(ret.c_str(), R_OK) == 0)
			return ret;
		return X::getResFullName("icons/folder.png");
	}

	string getAppFolderIconFname() {
		//app-group directories use the folder-with-app-badge icon
		char fname[FS_FULL_NAME_MAX+1] = {0};
		x_get_theme_fname(X_THEME_ROOT, "xapps", "icons/app.png", fname, FS_FULL_NAME_MAX);
		string ret = fname;
		if(access(ret.c_str(), R_OK) == 0)
			return ret;
		return X::getResFullName("icons/app.png");
	}

	string getNshIconFname() {
		//default icon for NSH apps without their own res/icon.png
		char fname[FS_FULL_NAME_MAX+1] = {0};
		x_get_theme_fname(X_THEME_ROOT, "xapps", "icons/nsh.png", fname, FS_FULL_NAME_MAX);
		string ret = fname;
		if(access(ret.c_str(), R_OK) == 0)
			return ret;
		return X::getResFullName("icons/nsh.png");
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
			graph_t* i = get_icon(icon, icon_size);
			if(i == NULL)
				return;
			/*if(i->w != icon_size) {
				img = graph_scalef(i, ((float)icon_size) / ((float)i->w));
				graph_free(i);
			}
			else 
				img = i;
			item->iconImg = img;
				*/
			item->iconImg = i;
			img = i;
		}

		/*center the icon inside the area above the bottom title strip
		  (title text height + titleMargin below it); use the measured
		  title height and the real scaled icon height, like dx does*/
		uint32_t tw, th;
		font_text_size(item->app.c_str(), theme->getFont(), theme->basic.fontSize, &tw, &th);
		int dx = (w - img->w)/2;
		int dy = (h - (int)(th + titleMargin) - img->h) / 2;
		if(dy < 0)
			dy = 0;
		graph_blt_alpha(img, 0, 0, img->w, img->h,
				g, x+dx, y+dy, img->w, img->h, 0xff);
	}

	void drawTitle(graph_t* g, int at, XTheme* theme, int x, int y, int w, int h) {
		const char* title = items[at].app.c_str();
		uint32_t tw, th;
		font_text_size(title, theme->getFont(), theme->basic.fontSize, &tw, &th);
		/*centre only when the title fits; a too-long title stays left-aligned
		  so the clipped view keeps its beginning instead of spilling both ends*/
		if((int32_t)tw < w)
			x += (w - (int32_t)tw)/2;
		y += h - (int32_t)(th + titleMargin); /*title pinned to bottom, margin below it*/
		graph_draw_text_font(g, x, y, title, theme->getFont(), theme->basic.fontSize, theme->basic.fgColor);
	}

protected:
	/*progressive loading: fetch apps (info + icon) step by step inside
	  the event loop so each loaded app is painted as soon as ready*/
	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		loadAppsStep();
	}

	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index >= itemNum)
			return;

		if(index == itemSelected)
			graph_fill_round(g, r.x, r.y, r.w, r.h, 6, theme->basic.selectBGColor);

		drawIcon(g, index, theme, r.x , r.y, r.w, r.h);
		drawTitle(g, index, theme, r.x , r.y, r.w, r.h);
	}

	void onUnselect(int index) {
		getWin()->close();
	}

	void onEnter(int index) {
		if(index < 0 || index >= loadCount)
			return;

		if(items[index].isDir) {
			/*enter an app group directory, or go back via ".."*/
			startLoadApps(items[index].fname.c_str());
			return;
		}

		if(items[index].isNsh) {
			/*NSH app package: run the runtime on the package directory
			  instead of entering it*/
			string cmd = "/bin/nshrt " + items[index].fname;
			x_exec(cmd.c_str());
		}
		else
			x_exec(items[index].fname.c_str());
		if(!_launcher)
			getWin()->close();
	}

	bool onIM(xevent_t* ev) {
		if(ev->value.im.value == KEY_ESC) {
			if(!_launcher)
				getWin()->close();
			return true;
		}
		return Grid::onIM(ev);
	}
public:
	AppGrid() {
		iconSize = 32;
		scrollerV = NULL;
		dirp = NULL;
		loadCount = 0;
		cwd = "/apps";
		for(int i=0; i<ITEM_MAX; i++)
			memset(&items[i], 0, sizeof(item_t));
	}

	~AppGrid() {
		if(dirp != NULL)
			closedir(dirp);
		clearItem();
	}

	bool startLoadApps(const char* dir = "/apps") {
		if(dirp != NULL) {
			closedir(dirp);
			dirp = NULL;
		}
		clearItem();
		loadCount = 0;
		cwd = dir;
		itemStart = 0;
		pixelOffset = 0;
		itemSelected = 0;

		/*inside a sub directory, the first item goes back to the parent*/
		if(cwd != "/apps") {
			string parent = cwd;
			size_t pos = parent.find_last_of('/');
			if(pos == string::npos || pos == 0)
				parent = "/apps";
			else
				parent = parent.substr(0, pos);

			items[0].app = "..";
			items[0].fname = parent;
			items[0].isDir = true;
			items[0].icon = getFolderIconFname();
			items[0].iconImg = get_icon(items[0].icon.c_str(), iconSize);
			loadCount = 1;
		}
		setItemNum(loadCount);
		updateScroller();
		update();

		dirp = opendir(cwd.c_str());
		if(dirp == NULL)
			return false;
		return true;
	}

	/*load as many apps as fit in the time budget, each one becomes
	  visible right after it is added*/
	void loadAppsStep(void) {
		if(dirp == NULL)
			return;

		uint64_t t0 = kernel_tic_ms(0);
		while(loadCount < ITEM_MAX) {
			struct dirent* it = readdir(dirp);
			if(it == NULL) {
				closedir(dirp);
				dirp = NULL;
				break;
			}

			if(it->d_name[0] == '.')
				continue;

			/*never list xapps itself in the top-level app grid*/
			if(cwd == "/apps" && strcmp(it->d_name, "xapps") == 0)
				continue;

			string path = cwd + "/" + it->d_name;
			/*launchable NSH packages become app items run via nshrt;
			  library/skill-only packages (like shared) stay hidden*/
			bool isNsh = false;
			if(isNshPackage(path)) {
				if(!isNshApp(path))
					continue;
				isNsh = true;
			}
			/*an app directory holds an executable named after itself;
			  other directories are multi-level app groups shown as folders*/
			string exe = path + "/" + it->d_name;
			bool isApp = isNsh || access(exe.c_str(), F_OK) == 0;
			if(!isApp && it->d_type != DT_DIR)
				continue;

			int i = loadCount;
			items[i].app = it->d_name;
			items[i].isDir = !isApp;
			items[i].isNsh = isNsh;
			if(isApp) {
				items[i].fname = isNsh ? path : exe;
				items[i].icon = getIconFname(it->d_name);
				/*NSH apps often ship no res/icon.png: use the default nsh icon*/
				if(isNsh && access(items[i].icon.c_str(), R_OK) != 0)
					items[i].icon = getNshIconFname();
			}
			else {
				items[i].fname = path;
				items[i].icon = getAppFolderIconFname();
			}
			items[i].iconImg = get_icon(items[i].icon.c_str(), iconSize);
			loadCount++;
			setItemNum(loadCount);
			update();

			if((kernel_tic_ms(0) - t0) >= LOAD_BUDGET_MS)
				break;
		}

		if(dirp != NULL && loadCount >= ITEM_MAX) {
			closedir(dirp);
			dirp = NULL;
		}
	}

	void setIconSize(uint32_t size) {
		iconSize = size;
	}
};

static uint32_t _itemSize = 96;
static uint32_t _fontSize = 0;

static int doargs(int argc, char* argv[]) {
	int opt_index = 0;
    static struct option long_opts[] = {
        {"launcher", no_argument, 0, 'l'},
        {"item_size",  required_argument, 0, 'i'},
        {"font_size",  required_argument, 0, 'f'},
        {0, 0, 0, 0}
    };

	int c = 0;
	while (c != -1) {
		c = getopt_long (argc, argv, "li:f:", long_opts, &opt_index);
		if(c == -1)
			break;

		switch (c) {
		case 'l':
			_launcher = true;
			break;
		case 'i':
			_itemSize = atoi(optarg);
			break;
		case 'f':
			_fontSize = atoi(optarg);
			break;
		default:
			c = -1;
			break;
		}
	}
	return optind;
}

int main(int argc, char** argv) {
	_launcher = false;
	doargs(argc, argv);

	X x;
	WidgetWin win;
	XTheme* theme = win.getTheme();
	if(_fontSize > 0)
		theme->setFont("system", _fontSize);
	theme->basic.bgColor = 0x88000000;
	theme->basic.fgColor = 0xffffffff;
	theme->basic.selectBGColor = 0xdd888888;

	RootWidget* root = new RootWidget();
	root->setAlpha(true);
	win.setRoot(root);
	root->setType(Container::HORIZONTAL);

	/* scale item/icon sizes on high-DPI screens, same as xlauncher */
	uint32_t itemSize = X::hidpiSize(_itemSize);
	AppGrid* apps = new AppGrid();
	apps->setAlpha(true);
	apps->setItemSize(itemSize, itemSize);
	apps->setIconSize(itemSize*2/3);
	root->add(apps);
	root->focus(apps);

	Scroller* scrollerV = new Scroller();
	scrollerV->setAlpha(true);
	scrollerV->fix(X::hidpiSize(8), 0);
	root->add(scrollerV);
	apps->setScrollerV(scrollerV);

	if(_launcher) {
		if(!win.open(&x, -1, 0, 0, 0, 0, "xapps", 
			XWIN_STYLE_NO_FRAME | XWIN_STYLE_LAUNCHER | XWIN_STYLE_NO_BG_EFFECT, false)) {
			fprintf(stderr, "xapps: cannot open window\n");
			return 1;
		}
	}
	else {
		if(!win.open(&x, -1, 0, 0, 0, 0, "xapps", 
			XWIN_STYLE_NO_FRAME | XWIN_STYLE_NO_BG_EFFECT, false)) {
			fprintf(stderr, "xapps: cannot open window\n");
			return 1;
		}
	}

	/*show window first so the alpha background appears right away,
	  apps are then loaded and drawn progressively in the event loop*/
	apps->startLoadApps();

	if(_launcher)
		win.fullscreen();
	else
		win.max();

	win.setVisible(true);

	widgetXRun(&x, &win);
	return 0;
}
