#pragma once

// Short-lived index owned by the search window. Never interpret the query
// as a path or a command. Only launch installed programs and typed viewers.
class DesktopSearch : public Widget {
    enum { LIMIT = 384, MAX_DIRS = 96 };
    struct Result {
        string name, command, details, icon;
        graph_t* image = NULL;
    } entries[LIMIT];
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

    void add(const string& name, const string& command, const string& details, const string& icon) {
        if(count >= LIMIT || command.size() >= X_APP_NAME_MAX) return;
        Result& r = entries[count++];
        r.name = name;
        r.details = details;
        r.command = command;
        r.icon = icon;
    }

    void visit(const dirent* it) {
        if(!safeName(it->d_name)) return;
        string name = it->d_name;
        string path = dirs[nextDir] + "/" + name;
        if(path.size() >= FS_FULL_NAME_MAX) return;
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
            return;
        }
        if(nextDir == 0 || it->d_type != DT_REG) return;
        size_t pos = name.find_last_of('.');
        if(pos == string::npos) return;
        string ext = name.substr(pos);
        const char* app = NULL;
        if(ext==".png" || ext==".jpg" || ext==".jpeg" || ext==".gif") app="ximg";
        if(ext==".txt" || ext==".md" || ext==".json") app="xread";
        if(ext==".wav" || ext==".mp3" || ext==".ogg") app="SndPlayer";
        if(!app) return;
        add(name, string("/apps/")+app+"/"+app+" "+path, path, app);
    }

    void filter() {
        total = 0;
        for(int i=0; i<count; ++i) {
            const Result& r = entries[i];
            if(AppGrid::contains(r.name.c_str(),query.c_str()) ||
               AppGrid::contains(r.details.c_str(),query.c_str()) ||
               AppGrid::contains(r.icon.c_str(),query.c_str()))
                matches[total++] = i;
        }
        update();
    }

    void onTimer(uint32_t, uint32_t) override {
        if(nextDir >= dirCount) return;
        int old = count;
        uint64_t start = kernel_tic_ms(0);
        do {
            if(!dir) dir = opendir(dirs[nextDir].c_str());
            dirent* it = dir ? readdir(dir) : NULL;
            if(it) visit(it);
            else {
                if(dir) closedir(dir);
                dir = NULL;
                ++nextDir;
            }
        } while(nextDir < dirCount && count < LIMIT && kernel_tic_ms(0)-start < 12);
        if(count == LIMIT) nextDir = dirCount;
        if(old != count || nextDir == dirCount) filter();
    }

    void launch(int at) {
        if(at < 0 || at >= total) return;
        x_exec(entries[matches[at]].command.c_str());
        getWin()->close();
    }

    bool onIM(xevent_t* ev) override {
        if(ev->state!=XIM_STATE_PRESS) return false;
        int key = ev->value.im.value;
        if(key==KEY_ESC) { getWin()->close(); return true; }
        if(key==KEY_ENTER || key==10) { launch(selected); return true; }
        if(key==KEY_UP || key==KEY_DOWN) {
            if(total) selected = (selected + total + (key==KEY_UP ? -1 : 1)) % total;
            update();
            return true;
        }
        if(key==KEY_BACKSPACE || key==CONSOLE_LEFT) {
            if(!query.empty()) query = query.substr(0,query.size()-1);
        } else if(key>=32 && key<127 && query.size()<32) query += (char)key;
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
            graph_draw_text_font_align(g,left,top,width,row,str,theme->getFont(),font,
                    color,FONT_ALIGN_LEFT|FONT_ALIGN_V_CENTER);
        };
        graph_fill_round(g,x+pad,y+row/3,size,size,size/2,0xffbfd6ff);
        graph_fill_round(g,x+pad+2,y+row/3+2,size-4,size-4,size/2-2,0xff35466a);
        for(int i=0;i<size/3;++i)
            graph_set(g,x+pad+size-3+i,y+row/3+size-3+i,3,3,0xffbfd6ff);
        text(x+row,y,r.w-row,query.empty() ? "Search apps, settings and files" : query.c_str(),
                size,query.empty()?0xffd0dcf3:0xffffffff);
        graph_set(g,x,y+row-1,r.w,1,0x58ffffff);
        if(!total) text(x+pad,y+row,r.w-pad,nextDir<dirCount?"Searching...":"No results",size,0xffc9d7ea);
        for(int j=0; j<rows; ++j) {
            int at = (selected/rows)*rows+j;
            if(at >= total) break;
            Result& item = entries[matches[at]];
            int top = y + (j+1)*row;
            if(selected==at)
                graph_fill_round(g,x+pad/2,top+2,r.w-pad,row-4,pad/2,0xff356ddb);
            if(!item.image) {
                char icon[FS_FULL_NAME_MAX+1] = {};
                x_get_theme_fname(X_THEME_ROOT,item.icon.c_str(),"icon.png",icon,FS_FULL_NAME_MAX);
                item.image = get_icon(icon,row/2);
            }
            graph_t* img = item.image;
            if(img) graph_blt_alpha(img,0,0,img->w,img->h,g,x+pad,top+(row-img->h)/2,img->w,img->h,255);
            string label = item.name, detail = item.details;
            if(label.size()>21) label = label.substr(0,18)+"...";
            if(detail.size()>24) detail = "..."+detail.substr(detail.size()-21);
            text(x+row,top,r.w/2-row,label.c_str(),row/4,0xffffffff);
            text(x+r.w*3/5,top,r.w*2/5-pad,detail.c_str(),row/5,0xffdbe6ff);
        }
        text(x+pad,y+(rows+1)*row,r.w-pad,"Up / Down     Select       Enter     Open       Esc     Close",
                row/5,0xffc8daf8);
    }

public:
    DesktopSearch(int h,int n):row(h),rows(n) {
        setAlpha(true);
        dirs[dirCount++]="/apps";
        dirs[dirCount++]="/data";
        const char* home = getenv("HOME");
        if(home && !strncmp(home,"/home/",6) && safeName(home+6))
            dirs[dirCount++]=home;
    }
    ~DesktopSearch() {
        if(dir) closedir(dir);
        for(int i=0;i<count;++i) if(entries[i].image) graph_free(entries[i].image);
    }
};

class SearchWindow : public WidgetWin {
    void onUnfocus() override { close(); }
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
    root->add(search);
    root->focus(search);
    win.setTimer(30);
    if(!win.open(&x,-1,desk.x+(desk.w-w)/2,desk.y+(desk.h-h)/3,w,h,
            "Search",XWIN_STYLE_NO_TITLE|XWIN_STYLE_NO_RESIZE|XWIN_STYLE_NO_BG_EFFECT)) return 1;
    widgetXRun(&x,&win);
    return 0;
}
