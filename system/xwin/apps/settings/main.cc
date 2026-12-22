#include "UI.h"
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <ewoksys/keydef.h>
#include <ctype.h>

using namespace Ewok;

namespace {
struct Entry {
    const char* id;
    const char* title;
    bool active;
    bool newGroup;
};
const Entry entries[]={
    {"account","EwokOS Account",false,false},{"family","Family",false,false},
    {"wifi","Wi-Fi",true,true},{"bluetooth","Bluetooth",true,false},
    {"network","Network",true,false},{"vpn","VPN",false,false},{"battery","Battery",true,false},
    {"general","General",true,true},{"access","Accessibility",false,false},
    {"appearance","Appearance",false,false},{"dock","Desktop & Dock",false,false},
    {"display","Displays",false,false},{"menu","Menu Bar",false,false},
    {"siri","Siri",false,false},{"spotlight","Spotlight",false,false},{"wallpaper","Wallpaper",false,false},
    {"notifications","Notifications",false,true},{"sound","Sound",false,false},
    {"focus","Focus",false,false},{"screen","Screen Time",false,false},
    {"screenlock","Lock Screen",false,true},{"privacy","Privacy & Security",false,false},
    {"touch","Touch ID & Password",false,false},{"users","Users & Groups",false,false}
};

int clamp(int n,int low,int high) {return n<low?low:n>high?high:n;}

string normalized(const char* s) {
    string out;
    for(;*s;s++) if(*s!='-' && *s!=' ') out+=(char)tolower((unsigned char)*s);
    return out;
}

struct Panel {
    int offset=0, limit=0;
    bool scroll(int delta) {
        int old=offset;
        offset=clamp(old+delta,0,limit);
        return old!=offset;
    }
    void scrollbar(UI ui,int right,int header) const {
        int height=ui.g->h-header;
        if(!limit || height<=0) return;
        int thumb=clamp(int((int64_t)height*height/(limit+height)),ui.px(18),height);
        int y=header+int((int64_t)(height-thumb)*offset/limit);
        int w=ui.px(2);
        graph_fill_round(ui.g,right-w-1,y,w,thumb,w/2,Style::resolve("bg-[#aeb5c0]").background);
    }
    void measure(int content,int height) {
        limit=content>height?content-height:0;
    }
};

class Settings : public Widget {
    font_t* face=font_new(DEFAULT_SYSTEM_FONT,true);
    const Entry* history[64]={entries+2};
    int index=0,last=0;
    vector<Target> targets;
    string query,pressedAction;
    int mx=-1,my=-1,divider=0,header=0,startY=0,anchor=0;
    double scale=1;
    bool menu=false,compact=false,editing=false,down=false,dragged=false;
    Panel side,content;
    Panel* drag=nullptr;

    void enter() {
        content.offset=0;
        pageEnter(history[index]->id);
    }

    void navigate(const char* id) {
        menu=false;
        for(const Entry& entry:entries) {
            if(!entry.active || strcmp(entry.id,id) || &entry==history[index]) continue;
            if(index==63) {
                for(int i=0;i<63;i++) history[i]=history[i+1];
                --index;
            }
            history[++index]=&entry;
            last=index;
            enter();
            break;
        }
    }

    void activate(const string& name) {
        editing=name=="search" || name=="clear";
        if(name=="clear") {query="";side.offset=0;}
        else if(name=="menu") menu=true;
        else if(name=="back" && index>0) {--index;enter();}
        else if(name=="next" && index<last) {++index;enter();}
        else if(!strncmp(name.c_str(),"nav:",4)) navigate(name.c_str()+4);
        else if(!editing && !name.empty()) pageAction(name.c_str());
    }

    string target() {
        for(size_t i=targets.size();i>0;--i)
            if(check_in_rect(mx,my,&targets[i-1].rect)) return targets[i-1].action;
        return "";
    }

    bool onMouse(xevent_t* ev) override {
        auto& m=ev->value.mouse;
        gpos_t pos=getInsidePos(m.x,m.y);
        string before=target();
        mx=pos.x;
        my=pos.y;
        Panel* panel=mx<divider ? &side : &content;
        bool changed=false;
        if(ev->state==MOUSE_STATE_MOVE && (m.button==MOUSE_BUTTON_SCROLL_UP || m.button==MOUSE_BUTTON_SCROLL_DOWN)) {
            changed=panel->scroll(m.button==MOUSE_BUTTON_SCROLL_UP?-72:72);
        } else if(ev->state==MOUSE_STATE_DOWN && m.button==MOUSE_BUTTON_LEFT) {
            getRoot()->focus(this);
            pressedAction=target();
            down=true;
            dragged=false;
            drag=my>=header ? panel : nullptr;
            startY=my;
            anchor=panel->offset;
            changed=true;
        } else if(ev->state==MOUSE_STATE_DRAG && down && drag) {
            if(abs(startY-my)>4*scale) dragged=true;
            if(dragged) changed=drag->scroll(anchor+startY-my-drag->offset);
        } else if(ev->state==MOUSE_STATE_UP) {
            if(dragged) mx=my=-1;
            down=false;
            drag=nullptr;
            changed=true;
        } else if(ev->state==MOUSE_STATE_CLICK && m.button==MOUSE_BUTTON_LEFT) {
            // xserverd synthesizes CLICK after UP. Never dispatch both.
            const auto name=target();
            if(!dragged && name==pressedAction) activate(name);
            pressedAction="";
            mx=my=-1;
            changed=true;
        }
        if(changed || before!=target()) update();
        return true;
    }

    bool onIM(xevent_t* ev) override {
        if(!editing || ev->state!=XIM_STATE_PRESS) return false;
        int key=ev->value.im.value;
        if(key==KEY_ESC) {query="";editing=false;}
        else if(key==KEY_BACKSPACE || key==CONSOLE_LEFT) {
            if(!query.empty()) query=query.substr(0,query.size()-1);
        } else if(key>=32 && key<127 && query.size()<64) query+=(char)key;
        else return false;
        side.offset=0;
        update();
        return true;
    }

    void sidebar(UI ui,int width,int h,int head) {
        ui.box(0,0,width,h,"bg-[#ededf0]");
        ui.box(width-1,0,1,h,"bg-[#d6d6da]");
        int sw=width-23;
        ui.hit("search",11,(head-31)/2,sw,31,editing?
            "bg-white border border-[#0576ed] rounded-full":"bg-[#f9f9fb] border border-[#cdced4] rounded-full",16);
        ui.icon("search",20,head/2,17,"#81818a");
        // Search accepts ASCII setting names. Keep the end of long queries
        // and the insertion point inside the search field.
        const char* shown=query.c_str();
        uint32_t tw=0,th=0;
        while(*shown) {
            font_text_size(shown,face,ui.px(14),&tw,&th);
            if(int(tw)<=ui.px(sw-67)) break;
            ++shown;
        }
        ui.label(query.empty()?"Search":shown,43,head/2,sw-63,14,
                 query.empty()?"text-[#83838b]":"text-[#202025]");
        if(editing) ui.box(43+int(tw/scale),head/2-9,1,18,"bg-[#0576ed]");
        if(!query.empty()) {
            ui.hit("clear",width-43,head/2-15,29,30,nullptr);
            ui.label("×",width-43,head/2,28,17,"text-[#65656c]","center");
        }
        graph_set_clip(ui.g,0,header,divider,ui.g->h-header);
        ui.top=header-side.offset;
        const string q=normalized(query.c_str());
        int y=0;
        for(const Entry& e:entries) {
            if(!q.empty() && normalized(e.title).find(q)==string::npos) continue;
            if(q.empty() && e.newGroup) y+=12;
            bool account=&e==entries, selected=&e==history[index];
            int row=account?47:34, x=account?49:38;
            if(e.active) ui.hit((string("nav:")+e.id).c_str(),9,y,width-19,row,
                selected?"bg-[#0576ed]":"hover:bg-[#dfdfe4] active:bg-[#d2d2da]",9);
            ui.icon(e.id,18,y+row/2,account?32:21);
            ui.label(e.title,x+9,y+row/2,width-24-x,width<220?13:14,
                     selected?"text-white font-bold":"text-[#202025]");
            y+=row;
        }
        if(!y) ui.label("No results",0,26,width,14,"text-[#66666c]","center");
        side.measure(ui.px(y+12),ui.g->h-header);
        side.scrollbar(ui,divider,header);
    }

    void page(UI ui,int width,int head) {
        int nav=compact?55:17, cy=head/2;
        if(compact) {
            ui.hit("menu",6,cy-18,42,36);
            ui.icon("menu",15,cy,24);
        }
        ui.box(nav,cy-18,73,36,"bg-[#fafafa] border border-[#dedee2] rounded-full",18);
        ui.box(nav+35,cy-10,1,20,"bg-[#d2d2d7]");
        for(int i=0;i<2;i++) {
            bool enabled=i?index<last:index>0;
            int x=nav+36*i;
            const char* key=i?"next":"back";
            if(enabled) ui.hit(key,x,cy-17,35,34,"hover:bg-[#e9e9ee] rounded-full",17);
            ui.icon(key,x+8,cy,19,enabled?"#25252a":"#aeafb4");
        }
        ui.label(history[index]->title,nav+87,cy,width-nav-93,17,"font-bold text-[#37373c]");
        graph_set_clip(ui.g,ui.left,header,ui.g->w-ui.left,ui.g->h-header);
        ui.top=header-content.offset;
        content.measure(ui.px(renderPage(ui,history[index]->id,width)),ui.g->h-header);
        content.scrollbar(ui,ui.g->w,header);
    }

    void onRepaint(graph_t* g,XTheme*,const grect_t& r) override {
        scale=x_hidpi_ratio();
        if(scale>r.w/580.) scale=r.w/580.;
        if(scale>r.h/380.) scale=r.h/380.;
        if(scale<1) scale=1;
        int w=int(r.w/scale), h=int(r.h/scale);
        compact=w<570;
        int width=compact?(menu?w:0):clamp(int(w*.296+.5),197,234),head=h<440?46:58;
        UI ui{g,face,scale,0,0,mx,my,down&&!dragged,targets};
        header=ui.px(head);
        divider=ui.px(width);
        const grect_t old=g->clip;
        // A resize or filtering can reduce the scroll extent.
        for(int pass=0;pass<2;pass++) {
            targets.clear();
            g->clip=old;
            graph_fill_rect(g,0,0,r.w,r.h,0xffffffff);
            if(width) sidebar(ui,width,h,head);
            g->clip=old;
            ui.left=divider;
            if(width<w) page(ui,w-width,head);
            bool moved=side.scroll(0);
            if(!content.scroll(0) && !moved) break;
            ui.left=0;
        }
        g->clip=old;
    }
    void onTimer(uint32_t,uint32_t) override {
        if(pageTick()) update();
    }
public:
    Settings(){enter();}
    ~Settings() override {if(face) font_free(face);}
};
}

int main() {
    X x;
    WidgetWin win;
    grect_t d;
    if(!X::getDesktopSpace(d,0)) return 1;
    int top=x_hidpi_size(32)-d.y;
    top=(top>0?top:0)+x_hidpi_size(40);
    int margin=x_hidpi_size(8);
    int w=clamp(d.w-2*margin,1,x_hidpi_size(800));
    int h=clamp(d.h-top-2*margin,1,x_hidpi_size(650));
    auto* root=new RootWidget();
    win.setRoot(root);
    root->setType(Container::VERTICAL);
    auto* settings=new Settings();
    root->add(settings);
    if(!win.open(&x,-1,d.x+(d.w-w)/2,d.y+top+(d.h-top-h)/2,w,h,"System Settings",XWIN_STYLE_NORMAL,false)) return 1;
    root->focus(settings);
    win.setTimer(1);
    win.setVisible(true);
    printf("SETTINGS_READY\n");
    fflush(stdout);
    widgetXRun(&x,&win);
    return 0;
}
