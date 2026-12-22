#pragma once
#include <vector>
#include <memory>
#include <fcntl.h>
#include <ewoksys/vfs.h>
#include "SearchInput.h"

// User-owned in-memory index, retained when the search popup hides. Never interpret the query
// as a path or a command. Only launch installed programs and typed viewers.
class DesktopSearch : public Widget {
    enum { LIMIT = 8192, MAX_DIRS = 1024 };
    struct Result {
        string name, command, details, icon, alias;
        shared_ptr<string> body;
        uint64_t checked = 0;
        uint32_t mtime = 0;
        size_t hit = string::npos;
        graph_t* image = NULL;
    };
    vector<Result> entries, staging;
    enum { MAX_BODY=2*1024*1024, MAX_TEXT=12*1024*1024 };
    int reader=-1, roots=0;
    size_t remaining=0, bytes=0;
    uint64_t nextScan=0;
    bool limited=false, scanning=false;
    char buffer[32768];
    SearchText::Pinyin ime;
    font_t* chinese = NULL;
    bool truncated = false;
    int rank[LIMIT];
    int count = 0, matches[LIMIT], total = 0, selected = 0;
    string query, dirs[MAX_DIRS];
    int nextDir = 0, dirCount = 0;
    DIR* dir = NULL;
    int row, rows;

    static bool safeName(const char* name) {
        if(!*name || *name == '.') return false;
        for(; *name; ++name)
            if(!isalnum((unsigned char)*name) && *name!='_' && *name!='-' && *name!='.')
                return false;
        return true;
    }

    // proc_exec accepts a command line, not argv. Quote a single argument
    // using cmain's grammar, escaping quotes and backslashes inside it.
    static string argument(const string& path) {
        string arg = "\"";
        for(size_t i=0; i<path.size(); ++i) {
            if(path[i]=='"' || path[i]=='\\') arg += '\\';
            arg += path[i];
        }
        return arg+"\"";
    }

    void add(const string& name, const string& command, const string& details, const string& icon) {
        if(staging.size() >= LIMIT || command.size() >= PROC_INFO_MAX_CMD_LEN) {
            limited = true;
            return;
        }
        staging.push_back(Result());
        Result& r = staging.back();
        r.name = name;
        r.details = details;
        r.command = command;
        r.icon = icon;
        if(nextDir == 0) {
            static const char* const titles[][2] = {
                {"xfinder","文件管理器"},{"xterm","终端"},{"calendar","日历"},
                {"calculator","计算器"},{"clock","时钟"},{"SndPlayer","音乐"},
                {"xapps","应用程序"},{"xcores","活动监视器"},{"xwm_theme","外观"},
                {"xprocs","进程"},{"xread","阅读器"},{"ximg","图片"},{"xwifi","无线网络"},
                {"xbt","蓝牙"},{"xlog","日志"},{"xfonts","字体"},{"xtheme","主题"}
            };
            for(auto& t:titles) if(icon==t[0]) {r.alias=t[1]; break;}
            if(command == monitorExe && hasMonitor()) {
                r.name = "xprocs";
                r.alias = monitorAliases;
            }
            if(details=="Settings") r.alias+=" 设置";
        }
    }

    void visit(const dirent* it) {
        if(!it->d_name[0] || it->d_name[0]=='.') return;
        if(nextDir == 0 && !safeName(it->d_name)) return;
        for(const unsigned char* c=(const unsigned char*)it->d_name; *c; ++c)
            if(*c=='/' || *c<32 || *c==127) return;
        string name = it->d_name;
        string path = dirs[nextDir] + "/" + name;
        if(path.size() >= FS_FULL_NAME_MAX) {limited=true;return;}
        if(it->d_type == DT_DIR) {
            if(nextDir == 0) {
                string exe = path + "/" + name;
                if(access(exe.c_str(), F_OK) != 0) return;
                bool pref = name=="xwifi" || name=="xbt" || name=="xwm_theme" ||
                            name=="xtheme" || name=="xfonts";
                if(name=="nsh") exe += " --gallery";
                add(AppGrid::displayName(name.c_str()), exe,
                        pref ? "Settings" : "Application", name);
            }
            else if(dirCount < MAX_DIRS) dirs[dirCount++] = path;
            else limited = true;
            return;
        }
        if(nextDir == 0 || it->d_type != DT_REG) return;
        size_t pos = name.find_last_of('.');
        if(pos == string::npos) return;
        string ext = name.substr(pos);
        for(size_t i=0; i<ext.size(); ++i)
            ext[i]=(char)tolower((unsigned char)ext[i]);
        const char* app = NULL;
        if(ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".gif") app="ximg";
        if(ext==".txt" || ext==".md" || ext==".json" || ext==".log" || ext==".csv" || ext==".ini" || ext==".xml") app="xread";
        if(ext==".wav" || ext==".mp3" || ext==".ogg") app="SndPlayer";
        if(!app) return;
        fsinfo_t& info=dir->kids[it->d_off];
        if(vfs_check_access(getpid(),&info,R_OK)!=0) return;
        size_t index=staging.size();
        add(name, string("/apps/")+app+"/"+app+" "+argument(path), path, app);
        if(index==staging.size() || strcmp(app,"xread") || info.stat.size<=0) return;
        if(info.stat.size>MAX_BODY || bytes+info.stat.size>MAX_TEXT) {
            limited=true;
            return;
        }
        Result& r=staging.back();
        r.mtime=info.stat.mtime;
        r.checked=kernel_tic_ms(0);
        bytes+=info.stat.size;
        // Reuse unchanged documents. Metadata timestamps can be coarse, so
        // periodically verify even equal-length writes on the same inode.
        if(index<entries.size()) {
            const Result& old=entries[index];
            if(old.body && old.details==path && old.body->size()==(size_t)info.stat.size &&
                    old.mtime==r.mtime && r.checked-old.checked<3000) {
                r.checked=old.checked;
                r.body=old.body;
                return;
            }
        }
        reader=open(path.c_str(),O_RDONLY);
        if(reader<0) return;
        r.body=make_shared<string>();
        remaining=info.stat.size;
        r.body->reserve(remaining);
    }

    void readChunk() {
        Result& r=staging.back();
        int n=read(reader,buffer,remaining<sizeof(buffer)?remaining:sizeof(buffer));
        if(n<=0 || memchr(buffer,0,n)) {
            r.body.reset();
            remaining=0;
        } else {
            for(int i=0;i<n;++i)
                if((unsigned char)buffer[i]<32) buffer[i]=' ';
            r.body->append(buffer,n);
            remaining-=n;
        }
        if(!remaining) {close(reader);reader=-1;}
    }

    static string excerpt(const Result& item) {
        const string& body=*item.body;
        size_t i=item.hit;
        for(int j=0;j<4 && i;j++) i=SearchText::previous(body,i);
        return SearchText::fit(body.substr(i,96),23,false);
    }

    // Stable counting sort preserves the launcher's natural order within
    // each tier. As new directory batches arrive keep the highlighted file.
    void filter(const string& keep="") {
        int offsets[6]={};
        const char* q=query.c_str();
        for(int i=0; i<count; ++i) {
            Result& r = entries[i];
            r.hit=string::npos;
            const char* n=r.name.c_str();
            int tier = 5;
            const char* match = strcasestr(n,q);
            if(!*q || (match==n && r.name.size()==query.size())) tier=0;
            else if(match==n) tier=1;
            else if(match || (!r.alias.empty() && strcasestr(r.alias.c_str(),q))) tier=2;
            else if(AppGrid::contains(r.details.c_str(),q) ||
                    AppGrid::contains(r.icon.c_str(),q)) tier=3;
            if(*q && r.body) {
                const char* hit=strcasestr(r.body->c_str(),q);
                if(hit) {
                    r.hit=hit-r.body->c_str();
                    if(tier==5) tier=4;
                }
            }
            rank[i]=tier;
            offsets[tier]++;
        }
        total = count-offsets[5];
        selected = 0;
        for(int i=1; i<5; ++i) offsets[i]+=offsets[i-1];
        for(int i=count-1; i>=0; --i) if(rank[i]<5) {
            int at=--offsets[rank[i]];
            matches[at]=i;
            if(!keep.empty() && entries[i].command==keep) selected=at;
        }
        update();
    }

    void publish() {
        string keep;
        if(selected<total) keep=entries[matches[selected]].command;
        for(auto& r:entries) if(r.image) graph_free(r.image);
        entries.swap(staging);
        staging.clear();
        count=entries.size();
        truncated=limited;
        ime.clearIndex();
        for(const auto& r:entries)
            ime.index(r.alias.empty()?r.name:r.alias);
        ime.refresh();
        filter(keep);
    }

    // Build a replacement generation incrementally, never blank the
    // current results while scanning. No index files or privileged daemon.
    void onTimer(uint32_t, uint32_t) override {
        uint64_t start=kernel_tic_ms(0);
        if(!scanning) {
            if(start<nextScan) return;
            scanning=true;
            limited=false;
            bytes=nextDir=0;
            dirCount=roots;
        }
        do {
            if(reader>=0) {readChunk();continue;}
            if(nextDir>=dirCount || staging.size()>=LIMIT) {
                if(dir) {closedir(dir);dir=NULL;}
                if(staging.size()>=LIMIT) limited=true;
                scanning=false;
                nextScan=kernel_tic_ms(0)+950;
                publish();
                return;
            }
            const char* path=dirs[nextDir].c_str();
            if(!dir && access(path,R_OK|X_OK)==0) dir=opendir(path);
            dirent* it=dir?readdir(dir):NULL;
            if(it) visit(it);
            else {
                if(dir) closedir(dir);
                dir=NULL;
                ++nextDir;
            }
        } while(kernel_tic_ms(0)-start<12);
    }

    void launch(int at) {
        if(at < 0 || at >= total) return;
        x_exec(entries[matches[at]].command.c_str());
        getWin()->setVisible(false);
    }

    bool onIM(xevent_t* ev) override {
        if(ev->state!=XIM_STATE_PRESS) return false;
        int key = ev->value.im.value;
        if(key>=0x4e00 && key<=0x9fff) {
            ime.reset();
            if(query.size()+3<=128) {
                query+=(char)(0xe0|(key>>12));
                query+=(char)(0x80|((key>>6)&63));
                query+=(char)(0x80|(key&63));
                filter();
            }
            return true;
        }
        if(ime.handle(key,query)) { filter(); return true; }
        if(key==KEY_ESC) { getWin()->setVisible(false); return true; }
        if(key==KEY_ENTER || key==10) { launch(selected); return true; }
        if(key==KEY_UP || key==KEY_DOWN) {
            if(total) selected = (selected + total + (key==KEY_UP ? -1 : 1)) % total;
            update();
            return true;
        }
        if(key==KEY_BACKSPACE || key==CONSOLE_LEFT) {
            if(!query.empty()) query = query.substr(0,SearchText::previous(query,query.size()));
        } else if(key>=32 && key<127 && query.size()<128) query += (char)key;
        else return false;
        selected = 0;
        filter();
        return true;
    }

    bool onMouse(xevent_t* ev) override {
        if(ev->state != MOUSE_STATE_CLICK || ev->value.mouse.button != MOUSE_BUTTON_LEFT) return false;
        int y = ev->value.mouse.y-getScreenArea().y;
        if(y >= row && y < (rows+1)*row)
            launch((selected / rows)*rows + y/row - 1);
        return true;
    }

    void onRepaint(graph_t* g, XTheme* theme, const grect_t& r) override {
        int x = r.x, y = r.y, size = row/3, pad = row/4;
        graph_set(g,x,y,r.w,r.h,0x95121c38);
        auto text = [&](int left, int top, int width, const char* str, int font, uint32_t color) {
            font_t* face=theme->getFont();
            for(const unsigned char* c=(const unsigned char*)str; *c; ++c)
                if(*c>=128) {
                    if(!chinese) chinese=font_new("system-cn",true);
                    if(chinese) face=chinese;
                    break;
                }
            graph_draw_text_font_align(g,left,top,width,row,str,face,font,
                    color,FONT_ALIGN_LEFT|FONT_ALIGN_V_CENTER);
        };
        graph_fill_round(g,x+pad,y+row/3,size,size,size/2,0xffbfd6ff);
        graph_fill_round(g,x+pad+2,y+row/3+2,size-4,size-4,size/2-2,0xff35466a);
        for(int i=0;i<size/3;++i)
            graph_set(g,x+pad+size-3+i,y+row/3+size-3+i,3,3,0xffbfd6ff);
        string shown=SearchText::fit(query,39,true);
        text(x+row,y,r.w-row*3,query.empty() ? "Search apps, settings and files" : shown.c_str(),
                size,query.empty()?0xffd0dcf3:0xffffffff);
        text(x+r.w-row*2,y,row*2,ime.enabled?"Tab   中":"Tab   EN",row/5,0xffc8daf8);
        graph_set(g,x,y+row-1,r.w,1,0x58ffffff);
        if(!total) text(x+pad,y+row,r.w-pad,!nextScan?"Searching...":"No results",size,0xffc9d7ea);
        for(int j=0; j<rows; ++j) {
            int at = (selected/rows)*rows+j;
            if(at >= total) break;
            Result& item = entries[matches[at]];
            int top = y + (j+1)*row;
            if(selected==at)
                graph_fill_round(g,x+pad/2,top+2,r.w-pad,row-4,pad/2,0xff356ddb);
            if(!item.image && item.command == monitorExe && item.name == "xprocs")
                item.image = get_icon(monitorIcon,row/2);
            if(!item.image) {
                char icon[FS_FULL_NAME_MAX+1] = {};
                x_get_theme_fname(X_THEME_ROOT,item.icon.c_str(),"icon.png",icon,FS_FULL_NAME_MAX);
                item.image = get_icon(icon,row/2);
            }
            graph_t* img = item.image;
            if(img) graph_blt_alpha(img,0,0,img->w,img->h,g,x+pad,top+(row-img->h)/2,img->w,img->h,255);
            string label = item.name, detail = item.details;
            if(item.hit!=string::npos) detail=excerpt(item);
            else if(ime.enabled && !item.alias.empty()) detail=item.alias;
            label=SearchText::fit(label,23,false);
            detail=SearchText::fit(detail,27,true);
            text(x+row,top,r.w/2-row,label.c_str(),row/4,0xffffffff);
            text(x+r.w*3/5,top,r.w*2/5-pad,detail.c_str(),row/5,0xffdbe6ff);
        }
        string footer = ime.pending() ? ime.prompt() :
            ime.enabled ? "Pinyin     Space / 1-5   Commit     Tab   English" :
            "Tab   Pinyin      Up / Down   Select      Enter   Open      Esc   Close";
        if(!ime.pending() && truncated) footer = "Index limit reached     " + footer;
        text(x+pad,y+(rows+1)*row,r.w-pad,footer.c_str(),row/5,0xffc8daf8);
    }

public:
    DesktopSearch(int h,int n):row(h),rows(n) {
        setAlpha(true);
        dirs[dirCount++]="/apps";

        const char* home = getenv("HOME");
        if(home && !strncmp(home,"/home/",6) && safeName(home+6))
            dirs[dirCount++]=home;
        dirs[dirCount++]="/data";
        dirs[dirCount++]="/usr/share/doc";
        roots=dirCount;
    }
    void resetSearch() {
        ime.enabled=false;
        ime.reset();
        query.clear();
        filter();
    }
    ~DesktopSearch() {
        if(reader>=0) close(reader);
        if(chinese) font_free(chinese);
        if(dir) closedir(dir);
        for(int i=0;i<count;++i) if(entries[i].image) graph_free(entries[i].image);
    }
};

class SearchWindow : public WidgetWin {
    void onUnfocus() override { setVisible(false); }
public:
    DesktopSearch* search=NULL;
    void onHide() override { if(search) search->resetSearch(); }
};

static int desktopSearch() {
    X x;
    SearchWindow win;
    grect_t desk;
    if(!X::getDesktopSpace(desk,0) || desk.w<280 || desk.h<200) return 1;
    int row = X::hidpiSize(48);
    if(row>desk.w/13) row = desk.w/13;
    if(row>desk.h/6) row = desk.h/6;
    int rows = (desk.h-row)/row-2;
    if(rows>6) rows=6;
    int w=row*12, h=(rows+2)*row;
    win.getTheme()->setFont("Roboto-Medium",row/4);
    RootWidget* root = new RootWidget();
    root->setAlpha(true);
    win.setRoot(root);
    DesktopSearch* search = new DesktopSearch(row,rows);
    win.search=search;
    root->add(search);
    root->focus(search);
    win.setTimer(30);
    if(!win.open(&x,-1,desk.x+(desk.w-w)/2,desk.y+(desk.h-h)/3,w,h,
            "Search",XWIN_STYLE_NO_TITLE|XWIN_STYLE_NO_RESIZE|XWIN_STYLE_NO_BG_EFFECT|XWIN_STYLE_SPACE_POPUP)) return 1;
    widgetXRun(&x,&win);
    return 0;
}
