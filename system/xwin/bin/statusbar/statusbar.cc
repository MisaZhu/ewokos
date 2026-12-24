#include <Widget/WidgetWin.h>
#include <Widget/WidgetX.h>
#include <x++/X.h>
#include <unistd.h>
#include <fcntl.h>
#include <stdio.h>
#include <time.h>
#include <math.h>
#include <ewoksys/sys.h>
#include <ewoksys/vdevice.h>
#include <string.h>
#include "QuickPanel.h"

using namespace Ewok;

static const char* months[] = {
    "January","February","March","April","May","June",
    "July","August","September","October","November","December"
};
static const char* days[] = {"Sun","Mon","Tue","Wed","Thu","Fri","Sat"};
static const uint32_t white = 0xffffffff, coral = 0xffff795f;

static font_t* shellFont(XTheme* theme) {
    static font_t* face=font_new("Roboto-Medium",false);
    return face?face:theme->getFont();
}

static struct tm localNow() {
    time_t now = time(NULL);
    struct tm t = {};
    localtime_r(&now, &t);
    return t;
}

static void label(graph_t* g, font_t* font, const char* text, int x, int y,
                  int size, uint32_t color, bool bold=false) {
    uint32_t w, h;
    font_text_size(text, font, size, &w, &h);
    int left = x-int(w)/2, top = y-int(h)/2;
    graph_draw_text_font(g, left, top, text, font, size, color);
    if(bold) graph_draw_text_font(g, left+1, top, text, font, size, color);
}

// Rounded line segment with one pixel of edge coverage. All callers draw
// in their own root window, with no child clipping or transformations.
static void stroke(graph_t* g, float x, float y, float u, float v, float r, uint32_t color) {
    float a=u-x, b=v-y, len=a*a+b*b;
    int x0=(x<u?x:u)-r-1, y0=(y<v?y:v)-r-1;
    for(int j=y0;j<=(y>v?y:v)+r+1;j++) {
        for(int i=x0;i<=(x>u?x:u)+r+1;i++) {
            if(i<0 || j<0 || i>=g->w || j>=g->h)continue;
            float t=len>0 ? ((i-x)*a+(j-y)*b)/len : 0;
            t=t<0?0:t>1?1:t;
            float dx=i-x-t*a, dy=j-y-t*b;
            float cover=r+0.5f-sqrtf(dx*dx+dy*dy);
            if(cover<=0)continue;
            uint32_t alpha=cover>=1 ? 255 : (uint32_t)(cover*255);
            graph_pixel(g,i,j,(alpha<<24)|(color&0xffffff));
        }
    }
}

class DeskTile: public RootWidget {
    bool clockFace;
    int stamp;

    void background(graph_t* g,int n) {
        int radius=n/6;
        for(int j=0;j<n;j++) {
            float d=radius-0.5f-(j<n/2?j:n-1-j);
            int inset=d>0 ? radius-(int)(sqrtf(radius*radius-d*d)+0.5f) : 0;
            int tint=(n-j)*22/n;
            uint32_t glass=0x9e11132a+0x010101*tint;
            graph_set(g,inset,j,n-2*inset,1,glass);
            if(j==0 || j==n-1)
                graph_set(g,inset,j,n-2*inset,1,j==0?0x65ffffff:0x23ffffff);
            else {
                graph_set(g,inset,j,1,1,0x45ffffff);
                graph_set(g,n-inset-1,j,1,1,0x38ffffff);
            }
        }
    }

    void clock(graph_t* g,font_t* font,const struct tm& t,int n) {
        const float turn=6.283185307f;
        float c=(n-1)*0.5f;
        for(int i=0;i<60;i++) {
            bool major=i%5==0;
            float x=sinf(turn*i/60), y=-cosf(turn*i/60);
            float r1=n*(major?.391f:.412f), r2=n*.428f;
            stroke(g,c+x*r1,c+y*r1,c+x*r2,c+y*r2,n*(major?.006f:.003f),
                   major?white:0xffb1b4ca);
            if(i%15==0) {
                const char* face[]={"12","3","6","9"};
                label(g,font,face[i/15],c+x*n*.315f,c+y*n*.315f,n/10,white,true);
            }
        }
        float m=t.tm_min+t.tm_sec/60.f;
        float hands[]={(t.tm_hour+m/60)/12.f,m/60,t.tm_sec/60.f};
        float lengths[]={.208f,.326f,.37f}, widths[]={.016f,.012f,.005f};
        for(int i=0;i<3;i++) {
            float x=sinf(turn*hands[i])*n, y=-cosf(turn*hands[i])*n;
            float tail=i==2?.084f:.015f;
            stroke(g,c-tail*x,c-tail*y,c+lengths[i]*x,c+lengths[i]*y,n*widths[i],i==2?coral:white);
        }
        stroke(g,c,c,c,c,n*.023f,coral);
        stroke(g,c,c,c,c,n*.009f,0xff202335);
    }

    void calendar(graph_t* g,font_t* font,const struct tm& t,int n) {
        int year=t.tm_year+1900;
        const int length[]={31,28,31,30,31,30,31,31,30,31,30,31};
        int count=length[t.tm_mon];
        if(t.tm_mon==1 && year%4==0 && (year%100 || year%400==0))count++;
        int start=(t.tm_wday+36-t.tm_mday)%7;
        int rows=(start+count+6)/7;
        int step=n*62/100/rows, cell=n*86/700;
        const char* weekday[]={"S","M","T","W","T","F","S"};
        label(g,font,months[t.tm_mon],n/2,n*13/100,n/10,white,true);
        for(int k=0;k<7;k++)
            label(g,font,weekday[k],n/2+(k-3)*cell,n*26/100,n/17,0xffc7cbe0,true);
        for(int i=1;i<=count;i++) {
            int index=start+i-1;
            int x=n/2+(index%7-3)*cell, y=n*32/100+step/2+(index/7)*step;
            char num[16];
            snprintf(num,sizeof(num),"%d",i);
            bool today=i==t.tm_mday;
            if(today)stroke(g,x,y,x,y,(step<cell?step:cell)*.5f,coral);
            label(g,font,num,x,y,n/15,(today || (index%7!=0 && index%7!=6))?white:0xffbec2d4,today);
        }
    }
protected:
    void onRepaint(graph_t* g,XTheme* theme,const grect_t& r) {
        struct tm t=localNow();
        background(g,r.w);
        if(clockFace)clock(g,shellFont(theme),t,r.w);
        else calendar(g,shellFont(theme),t,r.w);
    }

    void onTimer(uint32_t,uint32_t) {
        struct tm t=localNow();
        int value=clockFace?t.tm_sec:t.tm_yday;
        if(stamp!=value){stamp=value;update();}
    }

    bool onEvent(xevent_t* e) {
        if(e->type!=XEVT_MOUSE || e->state!=MOUSE_STATE_CLICK)return false;
        x_exec(clockFace?"/apps/clock/clock":"/apps/calendar/calendar");
        return true;
    }
public:
    DeskTile(bool face):clockFace(face),stamp(-1){setAlpha(true);}
};

class MenuBar: public RootWidget {
    QuickPanel panel;
    int powerFD, battery, minute;
    bool charging;
    struct Item {int left,right;const char* app;};
    Item items[12 + X_SPACE_COUNT];
    int active = 0;
    int spaceLeft = 0, cell = 0;
    void selectSpace(int target) {
        proto_t in, out;
        PF->format(&in,"i",target);
        PF->init(&out);
        if(dev_cntl("/dev/x",X_DCNTL_SPACE,&in,&out)==0)
            active=proto_read_int(&out);
        PF->clear(&in);
        PF->clear(&out);
    }
    int used;
    void region(int x,int w,const char* app) {
        items[used++]={x,x+w,app};
    }
    void mark(graph_t* g,int x,int y,int s) {
        float d=s*.068f;
        stroke(g,x-7*d,y+4*d,x-d,y-5*d,d,white);
        stroke(g,x-d,y-5*d,x+5*d,y+4*d,d,white);
        stroke(g,x,y+4*d,x+4*d,y-2*d,d,white);
        stroke(g,x+4*d,y-2*d,x+8*d,y+4*d,d,white);
    }
protected:
    void onRepaint(graph_t* g,XTheme* theme,const grect_t& r) {
        font_t* font=shellFont(theme);
        graph_set(g,0,0,r.w,r.h,0x6512162d);
        graph_set(g,0,r.h-1,r.w,1,0x24ffffff);
        int c=r.h/2, size=r.h/2;
        used=0;
        struct tm t=localNow();
        char text[48];
        if(r.w>=650)
            snprintf(text,sizeof(text),"%s  %.3s %d   %02d:%02d",days[t.tm_wday],months[t.tm_mon],t.tm_mday,t.tm_hour,t.tm_min);
        else snprintf(text,sizeof(text),"%02d:%02d",t.tm_hour,t.tm_min);
        uint32_t w,h;
        font_text_size(text,font,size,&w,&h);
        int right=r.w-size-w;
        region(right-size/2,w+size*3/2,"/apps/calendar/calendar");
        label(g,font,text,right+w/2,c,size,white);
        int x=right-size*2;
        region(x-size,2*size,NULL);
        for(int i=-1;i<=1;i+=2) {
            int y=c+i*size/4;
            stroke(g,x-size*.45f,y,x+size*.45f,y,size*.15f,white);
            int dot=x+size*i/4;
            stroke(g,dot,y,dot,y,size*.115f,0xff343349);
        }
        if(battery>=0 && x>size*8) {
            x-=size*5/2;
            int width=size*6/5;
            graph_round(g,x-width/2,c-size/3,width,size*2/3,2,1,white);
            graph_set(g,x+width/2+1,c-size/6,2,size/3,white);
            graph_set(g,x-width/2+2,c-size/3+2,(width-4)*battery/100,size*2/3-4,
                      charging?0xff6bf4a8:white);
            region(x-size,2*size,NULL);
        }
        if(x>size*11) {
            x-=size*9/4;
            int half=size/2;
            for(int i=0;i<4;i++)
                graph_fill_round(g,x-half+i%2*(half+1),c-half+i/2*(half+1),
                                 half-2,half-2,half/4,white);
            region(x-size,2*size,"/apps/xapps/xapps");
        }
        if(x>size*14) {
            x-=size*9/4;
            graph_round(g,x-size/2,c-size/3,size,size*2/3,3,2,white);
            stroke(g,x,c+size*.30f,x,c+size*.46f,1,white);
            stroke(g,x-size*.25f,c+size*.46f,x+size*.25f,c+size*.46f,1,white);
            region(x-size,2*size,"/apps/xcores/xcores");
        }
        if(x>size*8) {
            x-=size*9/4;
            int radius=size*2/5;
            graph_round(g,x-radius-2,c-radius-2,2*radius,2*radius,radius,2,white);
            stroke(g,x+size*.19f,c+size*.19f,x+size*.49f,c+size*.49f,size*.13f,white);
            region(x-size,2*size,"/apps/xapps/xapps --search");
        }
        if(x>size*20) {
            x-=size*9/4;
            graph_round(g,x-size*2/3,c-size/2,size*4/3,size,3,2,white);
            graph_set(g,x-size/2,c-size/3,size/2,size*2/3,white);
            graph_set(g,x+2,c-size/3,size/2,size/4,white);
            graph_set(g,x+2,c+2,size/2,size/4,white);
            region(x-size,2*size,"@overview");
        }
        cell=0;
        if(x>size*15) {
            cell=size*7/4;
            spaceLeft=(r.w-cell*X_SPACE_COUNT)/2;
            if(spaceLeft+cell*X_SPACE_COUNT>x-size*2)
                spaceLeft=x-size*2-cell*X_SPACE_COUNT;
            x=spaceLeft;
            graph_fill_round(g,x,c-size*3/4,cell*X_SPACE_COUNT,size*3/2,
                             size*3/4,0x50b9d5ff);
            for(int i=0;i<X_SPACE_COUNT;i++) {
                int mid=x+cell*i+cell/2;
                if(i==active)
                    graph_fill_round(g,mid-size*2/3,c-size*2/3,size*4/3,
                                     size*4/3,size*2/3,white);
                char number[]={(char)('1'+i),0};
                label(g,font,number,mid,c,size*9/10,i==active?0xff193160:white);
            }
        }
        mark(g,size*7/4,c,size);
        region(0,size*3,"/apps/xapps/xapps");
        int left=size*3;
        const char* names[]={"EwokOS","Apps","Files","Terminal","Settings"};
        const char* apps[]={"xcores","xapps","xfinder","xterm","xtheme"};
        for(int i=0;i<5;i++) {
            font_text_size(names[i],font,size,&w,&h);
            if(left+(int)w>x-size*2)break;
            label(g,font,names[i],left+w/2,c,size,white,!i);
            region(left-size/2,w+size,apps[i]);
            left+=w+size*3/2;
        }
    }

    bool onEvent(xevent_t* ev) {
        if(ev->type!=XEVT_MOUSE || ev->state!=MOUSE_STATE_CLICK)return false;
        int x=ev->value.mouse.x;
        if(x>=spaceLeft && x<spaceLeft+cell*X_SPACE_COUNT) {
            if(panel.shown())panel.hide();
            selectSpace((x-spaceLeft)/cell);
            update();
            return true;
        }
        for(int i=0;i<used;i++) {
            if(x<items[i].left || x>=items[i].right)continue;
            const char* app=items[i].app;
            if(!app){panel.toggle(this);return true;}
            if(panel.shown())panel.hide();
            if(!strcmp(app,"@overview")) {selectSpace(-2);return true;}
            char file[80];
            if(*app!='/'){snprintf(file,sizeof(file),"/apps/%s/%s",app,app);app=file;}
            x_exec(app);
            return true;
        }
        if(panel.shown())panel.hide();
        return true;
    }

    void onTimer(uint32_t,uint32_t ticks) {
        struct tm t=localNow();
        if(t.tm_min!=minute){minute=t.tm_min;update();}
        if(ticks%5 || powerFD==-2)return;
        if(powerFD<0)powerFD=::open("/dev/power0",O_RDONLY);
        uint8_t p[3];
        if(powerFD>=0 && read(powerFD,p,sizeof(p))==3 && p[0] && p[2]<=100) {
            if(battery!=p[2] || charging!=!!p[1])update();
            charging=p[1];battery=p[2];
        }
    }

public:
    MenuBar():powerFD(-1),battery(-1),minute(-1),charging(false),used(0){
        setAlpha(true);
        // QEMU's power driver emits a test ramp, not a battery reading.
        sys_info_t sys={};
        sys_get_sys_info(&sys);
        if(!strcmp(sys.machine,"virt"))powerFD=-2;
        selectSpace(-1);
    }
    void desktopEvent(int action,int index) {
        if(action==X_BAR_SEARCH) {
            if(panel.shown())panel.hide();
            x_exec("/apps/xapps/xapps --search");
        }
        else if(action==X_BAR_SPACE) {
            active=index;
            update();
            refresh();
        }
    }
    ~MenuBar(){if(powerFD>=0)::close(powerFD);}
};

class StatusWin : public WidgetWin {
    void onEvent(xevent_t* e) override {
        if(e->type==XEVT_IM)
            static_cast<MenuBar*>(root)->desktopEvent(e->value.im.value,e->value.im.key_code);
        else WidgetWin::onEvent(e);
    }
};

int main() {
    X x;
    xscreen_info_t scr;
    if(!X::getScreenInfo(scr,0))return 1;
    int width=scr.size.w,height=scr.size.h;
    int barH=X::hidpiSize(20);
    if(barH<24 && height>=480)barH=24;
    const int style=XWIN_STYLE_NO_FOCUS|XWIN_STYLE_SPRITE|XWIN_STYLE_FROST;
    StatusWin bar;
    WidgetWin tiles[2];
    bar.setRoot(new MenuBar());
    bar.open(&x,0,0,0,width,barH,"statusbar",style|XWIN_STYLE_SYSBOTTOM);
    bar.setTimer(1);
    int size=width/10;
    if(size>252)size=252;
    if(size<174)size=174;
    if(height>=480 && width>=480) {
        int margin=size/6;
        for(int i=0;i<2;i++) {
            tiles[i].setRoot(new DeskTile(i==0));
            tiles[i].open(&x,0,margin+i*(size+size/10),barH+margin,size,size,
                          i?"Today":"Time",style|XWIN_STYLE_SYSBOTTOM);
            tiles[i].setTimer(1);
        }
    }
    widgetXRun(&x,&bar);
    return 0;
}
