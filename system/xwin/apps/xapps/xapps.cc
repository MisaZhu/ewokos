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
#include <dirent.h>

#include <getopt.h>
#include <ctype.h>

#include <string>
using namespace std;
using namespace Ewok;

typedef struct {
	string app;
	string fname;
	string icon;
	graph_t* iconImg;
	bool isDir; /*folder entry (app group or ".."), fname is a directory*/
} item_t;

#define ITEM_MAX 128
#define LOAD_BUDGET_MS 50 /*time budget per timer tick for progressive loading*/
static bool _launcher = false;

static const char monitorExe[] = "/apps/xprocs/xprocs";
static const char monitorIcon[] = "/apps/xprocs/res/icon.png";
static const char monitorAliases[] = "进程 活动监视器 Processes";

static bool hasMonitor() {
	return access("/apps/xprocs/res/App.tsx", R_OK) == 0 &&
		access(monitorExe, F_OK) == 0;
}

class SearchBar: public Widget {
public:
	string query;
    font_t* chinese=NULL;
    ~SearchBar() { if(chinese) font_free(chinese); }
	Widget* grid;
	bool onMouse(xevent_t* ev) override {
		if(ev->state==MOUSE_STATE_DOWN) getRoot()->focus(grid);
		return true;
	}
	void onRepaint(graph_t* g, XTheme* theme,const grect_t& r) override {
		int h=r.h*5/9, y=r.y+(r.h-h)/2, x=r.x+r.w/5, w=r.w*3/5;
		graph_fill_rect(g,r.x,r.y,r.w,r.h,theme->basic.bgColor);
		graph_fill_round(g,x,y,w,h,h/2,0xffe0e6f2);
		graph_fill_round(g,x+2,y+2,w-4,h-4,h/2-2,0xfffbfdff);
		int size=theme->basic.fontSize;
		int cx=x+h/2, cy=y+h/2-1;
		graph_circle(g,cx,cy,size/3,2,0xff75849e);
		graph_wline(g,cx+size/4,cy+size/4,cx+size/2,cy+size/2,2,0xff75849e);
		const char* label=query.empty()?"Search applications":query.c_str();
		uint32_t tw,th;
		font_t* face=theme->getFont();
        for(const unsigned char* p=(const unsigned char*)label; *p; ++p) {
            if(*p<128) continue;
            if(!chinese) chinese=font_new("system-cn",false);
            if(chinese) face=chinese;
            break;
        }
        font_text_size(label,face,size,&tw,&th);
        while(*label && (int)tw>w-2*h) {
            do { ++label; } while((*label&0xc0)==0x80);
            font_text_size(label,face,size,&tw,&th);
        }
        graph_draw_text_font(g,x+h,y+(h-(int)th)/2,label,face,size,
			query.empty()?0xff65748e:0xff1f3455);
	}
};

class AppGrid: public Grid {
	SearchBar* search;
	bool pinnedMonitor = false;
	bool legacyMonitorAliases = false;
	int matches[ITEM_MAX];
public:
	static const char* displayName(const char* name) {
		static const char* const names[][2]={
			{"xfinder","Files"},{"xterm","Terminal"},{"calendar","Calendar"},
			{"calculator","Calculator"},{"clock","Clock"},{"SndPlayer","Music"},
			{"xapps","Applications"},{"xcores","Activity"},{"xwm_theme","Appearance"},
			{"nsh","Native Shell"},{"xprocs","Processes"},{"xread","Reader"},
			{"ximg","Images"},{"xwifi","Wi-Fi"},{"xbt","Bluetooth"},
			{"xlog","Logs"},{"xfonts","Fonts"},{"xtheme","Themes"},
			{"activity","Activity Monitor"},
			{"settings","System Settings"},{"xeyes","Eyes"},{"multitouch","Touch"}
		};
		for(auto& pair:names) if(!strcmp(pair[0],name)) return pair[1];
		return name;
	}
	static const char* chineseName(const char* name) {
        static const char* const names[][2]={
            {"xfinder","文件管理器"},{"xterm","终端"},{"calendar","日历"},
            {"calculator","计算器"},{"clock","时钟"},{"SndPlayer","音乐"},
            {"xcores","活动监视器"},{"xwm_theme","外观"},{"xread","阅读器"},
            {"ximg","图片"},{"xwifi","无线网络"},{"xbt","蓝牙"},{"xfonts","字体"},
            {"xtheme","主题"},{"xprocs","进程"},{"xlog","日志"}
        };
        for(auto& pair:names) if(!strcmp(pair[0],name)) return pair[1];
        return "";
    }
    static bool contains(const char* text,const char* query) {
		if(!*query)return true;
		for(;*text;text++) {
			int i=0;
			while(query[i] && text[i] && tolower((unsigned char)query[i])==tolower((unsigned char)text[i])) i++;
			if(!query[i])return true;
		}
		return false;
	}
private:
	void refilter() {
		int n=0;
		for(int i=0;i<loadCount;i++) {
			const char* label=items[i].app.c_str();
			if(!search || contains(label,search->query.c_str()) ||
				(pinnedMonitor && i==0 && contains(monitorAliases,search->query.c_str())) ||
				(legacyMonitorAliases && i==0 && contains(displayName("activity"),search->query.c_str())) ||
				contains(displayName(label),search->query.c_str()) ||
                contains(chineseName(label),search->query.c_str())) matches[n++]=i;
		}
		setItemNum(n);
		update();
	}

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
		if(search && !items[at].isDir && !(pinnedMonitor && at==0)) title=displayName(title);
		uint32_t tw, th;
		uint32_t size=theme->basic.fontSize;
		font_text_size(title, theme->getFont(),size, &tw, &th);
		while(search && (int)tw>w-4 && size>10)
			font_text_size(title, theme->getFont(),--size, &tw, &th);
		x += (w - (int32_t)tw)/2;
		y += h - (int32_t)(th + titleMargin); /*title pinned to bottom, margin below it*/
		graph_draw_text_font(g, x, y, title, theme->getFont(),size, theme->basic.fgColor);
	}

protected:
	/*progressive loading: fetch apps (info + icon) step by step inside
	  the event loop so each loaded app is painted as soon as ready*/
	void onTimer(uint32_t timerFPS, uint32_t timerSteps) {
		loadAppsStep();
	}

	void drawBG(graph_t* g, XTheme* theme, const grect_t& r) {
		graph_fill_rect(g, r.x, r.y, r.w, r.h, theme->basic.bgColor);
		if(search && !itemNum && !dirp) {
			uint32_t tw,th;
			const char* message="No matching applications";
			font_text_size(message,theme->getFont(),theme->basic.fontSize,&tw,&th);
			graph_draw_text_font(g,r.x+(r.w-(int)tw)/2,r.y+r.h/3,message,
				theme->getFont(),theme->basic.fontSize,0xff65748e);
		}
	}

	void drawItem(graph_t* g, XTheme* theme, int32_t index, const grect_t& r) {
		if(index<0 || (uint32_t)index >= itemNum)
			return;

		if(index == itemSelected)
			graph_fill_round(g, r.x, r.y, r.w, r.h, search ? 18 : 6, theme->basic.selectBGColor);

		drawIcon(g, matches[index], theme, r.x , r.y, r.w, r.h);
		drawTitle(g, matches[index], theme, r.x , r.y, r.w, r.h);
	}

	void onUnselect(int index) {
		getWin()->close();
	}

	void onEnter(int index) {
		if(index < 0 || (uint32_t)index >= itemNum)
			return;
		index=matches[index];

		if(items[index].isDir) {
			/*enter an app group directory, or go back via ".."*/
			startLoadApps(items[index].fname.c_str());
			return;
		}

		if(search && items[index].fname=="/apps/nsh/nsh")
			x_exec("/apps/nsh/nsh --gallery");
		else x_exec(items[index].fname.c_str());
		if(!_launcher)
			getWin()->close();
	}

	bool onIM(xevent_t* ev) {
		if(search) {
			if(ev->state!=XIM_STATE_PRESS) return false;
			int key=ev->value.im.value;
			string& q=search->query;
            char han[4];
            bool commit=x_ime_utf8(key,han)!=0;
			if(key==KEY_BACKSPACE || key==CONSOLE_LEFT || (key==KEY_ESC && !q.empty()) ||
				(key>=32 && key<127) || commit) {
				if(key==KEY_ESC) q="";
				else if(key==KEY_BACKSPACE || key==CONSOLE_LEFT){
                    if(!q.empty()) {
                        size_t end=q.size()-1;
                        while(end && (q[end]&0xc0)==0x80) --end;
                        q=q.substr(0,end);
                    }
                }
                else if(commit) { if(q.size()<=57) q+=han; }
				else if(q.size()<60)q+=(char)key;
				itemStart=pixelOffset=itemSelected=0;
				search->update();
				refilter();
				return true;
			}
			if(!itemNum && key!=KEY_ESC) return true;
		}
		if(ev->value.im.value == KEY_ESC) {
			if(!_launcher)
				getWin()->close();
			return true;
		}
		return Grid::onIM(ev);
	}
public:
	AppGrid(SearchBar* bar):search(bar) {
		iconSize = 32;
		scrollerV = NULL;
		dirp = NULL;
		loadCount = 0;
		cwd = "/apps";
		for(int i=0; i<ITEM_MAX; i++)
			items[i].iconImg=NULL;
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
		if(search) {search->query="";search->update();}
		itemStart = 0;
		pixelOffset = 0;
		itemSelected = 0;

		/* Expose the installed monitor on the first paint, before the
		   timer walks /apps. Keep the old order for launchers and groups. */
		pinnedMonitor = search && cwd == "/apps" && hasMonitor();
		// Keep xprocs searchable as Processes, but reserve Activity Monitor
		// for the standalone app whenever its executable and UI are installed.
		legacyMonitorAliases = pinnedMonitor &&
			(access("/apps/activity/activity", F_OK) != 0 || access("/apps/activity/res/App.tsx", R_OK) != 0);
		if(pinnedMonitor) {
			items[0].app = "xprocs";
			items[0].fname = monitorExe;
			items[0].isDir = false;
			items[0].icon = access(monitorIcon, R_OK) == 0 ? string(monitorIcon) : getIconFname("xprocs");
			loadCount = 1;
		}
		else if(cwd != "/apps") {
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
		refilter();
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

			if(it->d_name[0] == '.' || (search && cwd=="/apps" && !strcmp(it->d_name,"xapps")) ||
					(pinnedMonitor && !strcmp(it->d_name,"xprocs")))
				continue;

			/*never list xapps itself in the top-level app grid*/
			if(cwd == "/apps" && strcmp(it->d_name, "xapps") == 0)
				continue;

			string path = cwd + "/" + it->d_name;
			/*an app directory holds an executable named after itself;
			  other directories are multi-level app groups shown as folders*/
			string exe = path + "/" + it->d_name;
			bool isApp = access(exe.c_str(), F_OK) == 0;
			if(!isApp && it->d_type != DT_DIR)
				continue;

			int i = loadCount;
			items[i].app = it->d_name;
			items[i].isDir = !isApp;
			if(isApp) {
				items[i].fname = exe;
				items[i].icon = getIconFname(it->d_name);
			}
			else {
				items[i].fname = path;
				items[i].icon = getAppFolderIconFname();
			}
			items[i].iconImg = get_icon(items[i].icon.c_str(), iconSize);
			loadCount++;
			refilter();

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

#include "DesktopSearch.h"

int main(int argc, char** argv) {
	if(argc==2 && !strcmp(argv[1],"--search")) return desktopSearch();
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
	grect_t desk;
	bool panel=!_launcher && !strcmp(theme->basic.name,"misawm") &&
		X::getDesktopSpace(desk,0) && desk.w>=480 && desk.h>=360;
	Container* body=root;
	SearchBar* search=NULL;
	if(panel) {
		if(_itemSize==96)itemSize=desk.w>=2200?156:desk.w>=1500?130:desk.w>=900?108:90;
		theme->basic.bgColor=0xfff0f4fb;
		theme->basic.fgColor=0xff192940;
		theme->basic.selectBGColor=0xffd3e3ff;
		theme->setFont("Roboto-Medium",_fontSize?_fontSize:itemSize/8);
		root->setAlpha(false);
		root->setType(Container::VERTICAL);
		search=new SearchBar();
		search->fix(0,itemSize*2/3);
		root->add(search);
		body=new Container();
		body->setType(Container::HORIZONTAL);
		root->add(body);
	}
	AppGrid* apps = new AppGrid(search);
	if(search) {search->grid=apps;apps->setItemMargin(itemSize/20);}
	apps->setAlpha(true);
	apps->setItemSize(itemSize, itemSize);
	apps->setIconSize(panel?itemSize*3/5:itemSize*2/3);
	body->add(apps);
	root->focus(apps);

	Scroller* scrollerV = new Scroller();
	scrollerV->setAlpha(true);
	scrollerV->fix(X::hidpiSize(8), 0);
	body->add(scrollerV);
	apps->setScrollerV(scrollerV);

	if(panel) {
		int w=itemSize*6+X::hidpiSize(8), h=itemSize*4+itemSize*2/3;
		if(w>desk.w-32)w=desk.w-32;
		if(h>desk.h-100)h=desk.h-100;
		if(!win.open(&x,-1,desk.x+(desk.w-w)/2,desk.y+(desk.h-h)/2,w,h,
			"Applications",XWIN_STYLE_NORMAL,false))return 1;
	}
	else if(_launcher) {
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
	else if(!panel)
		win.max();

	win.setVisible(true);

	widgetXRun(&x, &win);
	return 0;
}
