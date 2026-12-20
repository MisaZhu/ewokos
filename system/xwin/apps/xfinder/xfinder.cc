#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <WidgetEx/FileWidget.h>
#include <x++/X.h>
#include <unistd.h>
#include <ewoksys/proc.h>
#include <elf/elf.h>
#include <graph/graph_png.h>
#include <dirent.h>
#include <string>

using namespace std;
using namespace Ewok;

class FileManager: public FileWidget {
public:
	Widget *places=NULL, *location=NULL;
	FileManager(uint32_t itemSize,bool modern) : FileWidget(itemSize) {
		if(modern && children) children->hide(); // replaced by the interactive path bar
	}
	void go(const string& dir) {
		DIR* d=opendir(dir.c_str());
		if(!d) return;
		closedir(d);
		enter(dir);
		loadDir(dir);
		getRoot()->focus(this);
	}

private:
	bool check_elf(const string& fname) {
		elf_header_t header;
		if(elf_read_header(fname.c_str(), &header) != 0)
			return false;

		int pid = fork();
		if(pid == 0)  {
			proc_detach();
			proc_exec(fname.c_str());
			exit(0);
		}
		return true;
	}

protected:
	void onFile(const string& fname, const string& open_with) {
		if(check_elf(fname))
			return;

		char cmd[FS_FULL_NAME_MAX+1] = "";
		if(open_with.length() == 0)
			return;

		snprintf(cmd, FS_FULL_NAME_MAX, "%s \"%s\"", open_with.c_str(), fname.c_str());
		int pid = fork();
		if(pid == 0)  {
			proc_detach();
			setenv("X_APP_NAME", open_with.c_str());
			proc_exec(cmd);
			exit(0);
		}
	}

	void onPath(const string& pathname) {
		if(places) places->update();
		if(location) location->update();
	}
};

// The grid, selection, context menus and file associations remain FileWidget's.
class Places: public Widget {
	FileManager* files;
	int unit;
	struct Place { const char* label; const char* path; };
	const Place places[8]={
		{"Home","/home"},{"Applications","/apps"},{"Books","/data/books"},
		{"Sounds","/data/sounds"},{"EwokOS","/"},{"Data","/data"},
		{"System","/usr/system"},{"Temporary","/tmp"}
	};
	int row(int i) const {return (i+1)*unit+(i>=4?unit:0);}
	void symbol(graph_t* g,int i,int x,int y,uint32_t c) {
		int u=unit/5;
		if(i==0) {
			graph_wline(g,x-u,y,x,y-u,2,c);
			graph_wline(g,x,y-u,x+u,y,2,c);
			graph_fill_round(g,x-u+2,y-1,u*2-4,u,2,c);
		} else if(i==1) {
			for(int a=-u;a<=1;a+=u+1)for(int b=-u;b<=1;b+=u+1)
				graph_fill_round(g,x+a,y+b,u-1,u-1,2,c);
		} else if(i==2) {
			graph_fill_round(g,x-u,y-u+1,u-1,2*u-1,2,c);
			graph_fill_round(g,x+1,y-u+1,u-1,2*u-1,2,c);
		} else if(i==3) {
			graph_wline(g,x-u/2,y+u/2,x-u/2,y-u+2,2,c);
			graph_wline(g,x-u/2,y-u+2,x+u,y-u,3,c);
			graph_wline(g,x+u,y-u,x+u,y+u/3,2,c);
			graph_fill_circle(g,x-u/2-2,y+u/2,u/3,c);
			graph_fill_circle(g,x+u-2,y+u/3,u/3,c);
		} else if(i==4) {
			graph_fill_round(g,x-u,y-u+1,2*u,u+u/3,2,c);
			graph_fill_rect(g,x-u/2,y+u-2,u,2,c);
		} else {
			graph_fill_round(g,x-u,y-u+1,u,6,2,c);
			graph_fill_round(g,x-u,y-u/2,2*u,u+u/3,2,c);
		}
	}
public:
	Places(FileManager* fm,int size):files(fm),unit(size) {}
	void onRepaint(graph_t* g,XTheme* theme,const grect_t& r) override {
		graph_fill_rect(g,r.x,r.y,r.w,r.h,0xffebf1fa);
		graph_fill_rect(g,r.x+r.w-1,r.y,1,r.h,0xffdce3ef);
		int size=theme->basic.fontSize;
		int active=4;
		const string& path=files->getPath();
		for(int i=0;i<8;i++) {
			string prefix=string(places[i].path)+"/";
			if(path==places[i].path || path.find(prefix)==0) {
				active=i;
				break;
			}
		}
		for(int i=0;i<8;i++) {
			int x=r.x+unit/2, y=r.y+row(i);
			if(i==0 || i==4)
				graph_draw_text_font(g,x,y-unit*2/3,i==0?"Favorites":"Locations",
					theme->getFont(),size*4/5,0xff657891);
			if(i==active) graph_fill_round(g,r.x+unit/5,y+2,r.w-unit*2/5,unit-4,unit/5,0xffd0e2ff);
			symbol(g,i,x+unit/5,y+unit/2,0xff207de3);
			graph_draw_text_font(g,x+unit*2/3,y+(unit-font_get_height(theme->getFont(),size))/2,
				places[i].label,theme->getFont(),size,i==active?0xff1057af:0xff304460);
		}
	}
	bool onMouse(xevent_t* ev) override {
		if(ev->state!=MOUSE_STATE_CLICK || ev->value.mouse.button!=MOUSE_BUTTON_LEFT) return false;
		int y=ev->value.mouse.y-getScreenArea().y;
		for(int i=0;i<8;i++) if(y>=row(i) && y<row(i)+unit) files->go(places[i].path);
		return true;
	}
};

class Location: public Widget {
	FileManager* files;
	int unit;
	string paths[FS_FULL_NAME_MAX/2+1];
	int ends[FS_FULL_NAME_MAX/2+1], count=0;
public:
	Location(FileManager* fm,int size):files(fm),unit(size){}
	void onRepaint(graph_t* g,XTheme* theme,const grect_t& r) override {
		graph_fill_rect(g,r.x,r.y,r.w,r.h,0xfffafbfd);
		graph_fill_rect(g,r.x,r.y+r.h-1,r.w,1,0xffe4e9f3);
		int size=theme->basic.fontSize, cy=r.y+r.h/2, x=r.x+unit*2/3;
		const string& path=files->getPath();
		uint32_t arrow=path=="/"?0xff9aaabe:0xff2678db;
		graph_fill_round(g,x-unit/3,cy-unit/3,unit*2/3,unit*2/3,unit/6,0xffe8eff9);
		graph_wline(g,x+2,cy-unit/7,x-unit/10,cy,2,arrow);
		graph_wline(g,x-unit/10,cy,x+2,cy+unit/7,2,arrow);
		x+=unit*2/3;
		count=0;
		size_t pos=0;
		while(pos<path.size() && count<FS_FULL_NAME_MAX/2) {
			size_t end=pos?path.find('/',pos):1;
			if(end==string::npos) end=path.size();
			string name=pos?path.substr(pos,end-pos):"EwokOS";
			bool last=end==path.size();
			uint32_t tw,th;
			font_text_size(name.c_str(),theme->getFont(),size,&tw,&th);
			if(x+(int)tw>r.x+r.w-unit/3)break;
			graph_draw_text_font(g,x,cy-(int)th/2,name.c_str(),theme->getFont(),size,
				last?0xff152d47:0xff55728d);
			x+=tw+unit/3;
			paths[count]=path.substr(0,end);
			ends[count++]=x-r.x;
			if(!last) {
				graph_wline(g,x-2,cy-unit/9,x+3,cy,2,0xff97a8ba);
				graph_wline(g,x+3,cy,x-2,cy+unit/9,2,0xff97a8ba);
				x+=unit/3;
			}
			pos=end+(pos?1:0);
		}
	}
	bool onMouse(xevent_t* ev) override {
		if(ev->state!=MOUSE_STATE_CLICK || ev->value.mouse.button!=MOUSE_BUTTON_LEFT)return false;
		int x=ev->value.mouse.x-getScreenArea().x;
		if(x<unit) {
			string path=files->getPath();
			size_t end=path.find_last_of('/');
			files->go(end && end!=string::npos ? path.substr(0,end) : "/");
		} else {
			for(int i=0;i<count;i++) if(x<ends[i]) {files->go(paths[i]);break;}
		}
		return true;
	}
};

int main(int argc, char** argv) {
	X x;
	WidgetWin win;
	RootWidget* root = new RootWidget();
	win.setRoot(root);
	XTheme* theme=win.getTheme();
	grect_t desk;
	bool modern=!strcmp(theme->basic.name,"misawm") && X::getDesktopSpace(desk,0)
		&& desk.w>=480 && desk.h>=360;
	int w=0,h=0,left=-1,top=-1;
	int unit=modern?(desk.w>=2200?48:desk.w>=1500?40:desk.w>=980?34:30):30;
	FileManager* fm=new FileManager(modern?unit*3:X::hidpiSize(72),modern);
	root->setType(Container::HORIZONTAL);
	Container* body=root;
	if(modern) {
		theme->basic.bgColor=0xfffffefd;
		theme->basic.fgColor=0xff20354e;
		theme->basic.selectBGColor=0xffd6e9ff;
		theme->setFont("Roboto-Medium",unit*2/5);
		w=unit*26;
		h=unit*17;
		if(w>desk.w-36) w=desk.w-36;
		if(h>desk.h-unit*4) h=desk.h-unit*4;
		left=desk.x+(desk.w-w)/2;
		top=desk.y+(desk.h-h)/2;
		if(w>=650 && h>=unit*10) {
			fm->places=new Places(fm,unit);
			fm->places->fix(unit*5,0);
			root->add(fm->places);
		}
		body=new Container();
		body->setType(Container::VERTICAL);
		root->add(body);
		fm->location=new Location(fm,unit);
		fm->location->fix(0,unit*3/2);
		body->add(fm->location);
		fm->setMarginH(unit/3);
		fm->setMarginV(unit/3);
	}
	body->add(fm);
	root->focus(fm);

	if(!win.open(&x,-1,left,top,w,h,modern?"Files":"xfinder",XWIN_STYLE_NORMAL)) {
		/*no window means no work: exiting beats spinning headless with a
		  window that was never created (out of shm on a 4K screen)*/
		fprintf(stderr, "xfinder: cannot open window\n");
		return 1;
	}
	/*window shows right away; directory entries are loaded and drawn
	  progressively inside the event loop*/
	fm->go("/");
	widgetXRun(&x, &win);
	return 0;
}
