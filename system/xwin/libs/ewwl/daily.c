/* The six utilities share a small native shell. No X connection is opened. */
#include "daily.h"
#include <ewoksys/session.h>

desktop_t ui;
ew_theme_t daily_theme={
    .bg=0xfff1f5fa,.surface=0xffffffff,.ink=0xff162b44,.muted=0xff4b617e,
    .accent=0xff2364bc,.on_accent=0xffffffff,.border=0xffdce7f5,.focus=0xff2364bc,
    .terminal_bg=0xff15273e,.terminal_fg=0xffdaf4e9,.cursor=0xff75ddbc,
    .editor_bg=0xffffffff,.editor_fg=0xff162b44,.selection=0xff2364bc,.radius=7
};
const char *const titles[APPS]={"Files","Terminal","Settings","Images","Text Editor","Calendar"};
static const char *const keys[APPS]={"files","terminal","settings","images","editor","calendar"};
#include "app_text.h"
static int items,press,px,py,contacts,cancelled;
static struct item { int id,x,y,w,h; } hits[256];

int previous_char(const char *s,int n) {
    if(n>0) while(--n && (s[n]&0xc0)==0x80) {}
    return n;
}
int next_char(const char *s,int n) {
    if(s[n]) while((s[++n]&0xc0)==0x80) {}
    return n;
}
void status(const char *s) {
    snprintf(ui.message,sizeof(ui.message),"%s",s);
    ui.dirty=1;
}
void field(int mode) {
    ui.field=mode;
    if(++ui.token==0) ui.token++;
    if(ui.focused) ewwl_set_input(ui.window,mode ? ui.token:0);
    ui.dirty=1;
}
void box(int x,int y,int w,int h,uint32_t c) {
    if(w>0 && h>0) graph_fill_round(ui.g,x,y,w,h,daily_theme.radius,c);
}
static enum text_role role(int size) {
    if(size>=19) return TITLE_TEXT;
    return ui.view==TERMINAL && size>=16 ? TERM_TEXT:BODY_TEXT;
}
int advance(const char *s) {
    return app_glyph(NULL,0,0,role(16),16,0,app_next(&s));
}
const char *tail_text(const char *s,int width) {
    return app_tail(role(17),17,width,s);
}
void label(int x,int y,int w,int size,uint32_t color,const char *s) {
    if(w<1 || !*s) return;
    graph_set_clip(ui.g,x,y,w,size+7);
    app_line(ui.g,x,y,role(size),size,color,s);
    graph_unset_clip(ui.g);
}
void hit(int id,int x,int y,int w,int h) {
    if(items<256 && w>0 && h>0) hits[items++]=(struct item){id,x,y,w,h};
}
void button(int id,int x,int y,int w,const char *s,uint32_t color) {
    if(w<12) return;
    hit(id,x,y,w,38);
    box(x,y,w,38,color);
    graph_draw_text_font_align(ui.g,x,y,w,38,s,app_face(TITLE_TEXT,0),15,
                              color==SHADE ? INK:color==BLUE ? daily_theme.on_accent:0xffffffff,FONT_ALIGN_CENTER);
}
void footer(const char *fallback) {
    label(16,ui.g->h-29,ui.g->w-32,14,MUTED,*ui.message ? ui.message:fallback);
}
static int files_view(void) { return ui.app==FILES || ui.app==IMAGES || ui.app==EDITOR; }

static int draw(void) {
    int w=ewwl_width(ui.window),h=ewwl_height(ui.window);
    if(!ui.g || ui.g->w!=w || ui.g->h!=h) {
        if(ui.g) graph_free(ui.g);
        ui.g=graph_new(NULL,w,h);
        if(!ui.g) return -1;
    }
    items=0;
    graph_clear(ui.g,PAPER);
    if(w<420 || h<265) label(12,18,w-18,16,MUTED,"Enlarge the window for more space");
    else if(files_view()) files_paint();
    else tools_paint();
    ui.dirty=ewwl_present(ui.window,ui.g->buffer);
    return ui.dirty;
}

static int find(int x,int y) {
    for(int i=items-1;i>=0;i--) {
        struct item r=hits[i];
        if(x>=r.x && y>=r.y && x<r.x+r.w && y<r.y+r.h) return r.id;
    }
    return 0;
}
static void action(int id) {
    if(files_view()) files_action(id);
    else tools_action(id);
    ui.dirty=1;
}
static void scroll(int n) {
    if(!n) return;
    if(files_view()) files_scroll(n);
    else if(ui.view==TERMINAL) ui.scroll-=n;
    else if(ui.view==CALENDAR) tools_action(n>0 ? NEXT:PREV);
    ui.dirty=1;
}
static void input(const ewwl_event_t *e) {
    switch(e->type) {
    case EWWL_CLOSE:
        if(files_view()) files_action(0); else ui.quitting=1;
        break;
    case EWWL_FOCUS:
        ui.focused=e->focus;
        press=contacts=0;
        if(ui.focused) field(ui.field);
        else cancelled=1;
        break;
    case EWWL_THEME:
        memcpy(&daily_theme,e->text,sizeof(daily_theme));
        klog("P16_APP key=%s id=%u preview=%u bg=%x\n",keys[ui.app],
             daily_theme.id,daily_theme.preview,daily_theme.bg);
        ui.dirty=1;
        break;
    case EWWL_RESIZE:
        ui.dirty=1;
        break;
    case EWWL_BUTTON:
        if(e->code!=272) break;
        if(e->down) { px=e->x; py=e->y; press=find(px,py); }
        else {
            if(press && find(e->x,e->y)==press) {
                if(press==EDIT) files_click(e->x,e->y);
                else action(press);
            }
            press=0;
        }
        break;
    case EWWL_AXIS: scroll(e->y>0 ? 3:-3); break;
    case EWWL_TOUCH_DOWN:
        if(++contacts>1) { cancelled=1; break; }
        cancelled=0;
        px=e->x; py=e->y;
        break;
    case EWWL_TOUCH_MOTION:
        if(abs(px-e->x)>8 || abs(py-e->y)>8) cancelled=1;
        if(contacts==1 && abs(py-e->y)>=25) {
            scroll((py-e->y)/25);
            py=e->y;
        }
        break;
    case EWWL_TOUCH_UP:
        if(contacts && !--contacts && !cancelled) {
            int id=find(px,py);
            if(id==EDIT) files_click(px,py);
            else if(id) action(id);
        }
        break;
    case EWWL_TOUCH_CANCEL: contacts=0; cancelled=1; break;
    case EWWL_LONG_PRESS: cancelled=1; break;
    case EWWL_SCROLL:
        cancelled=1;
        if(abs(e->dy_fixed)>256) scroll(e->dy_fixed>0 ? -1:1);
        break;
    case EWWL_PINCH:
        if(ui.view==IMAGES) action(e->dx_fixed>256 ? LARGER:SMALLER);
        break;
    case EWWL_SETTINGS:
        if(ui.app==SETTINGS) tools_settings(e);
        break;
    case EWWL_SOFT_KEY:
        if(e->token!=ui.token) break;
        /* fall through */
    case EWWL_KEY:
        if(!ui.focused || (e->type==EWWL_KEY && !e->down)) break;
        if(files_view()) files_key(e->code,e->mods);
        else tools_key(e->code,e->mods);
        break;
    case EWWL_TEXT:
    case EWWL_PASTE:
        if(!ui.focused || !ui.field || e->token!=ui.token) break;
        if(files_view()) files_text(e->text);
        else tools_text(e->text);
        break;
    }
}
int main(int argc,char **argv) {
    if(argc<2 || argc>3) return 1;
    int a=0;
    while(a<APPS && strcmp(argv[1],keys[a])) a++;
    if(a==APPS) return 1;
    ui.app=ui.view=a;
    session_info_t self;
    if(session_get_by_uid(getuid(),&self) || self.uid!=(int)getuid() || self.home[0]!='/') return 1;
    snprintf(ui.home,sizeof(ui.home),"%s",self.home);
    char appid[64];
    snprintf(appid,sizeof(appid),"org.ewokos.%s",keys[a]);
    ui.window=ewwl_open_app(titles[a],720,540,appid,getenv("EW_START_TOKEN"));
    if(!ui.window) return 1;
    ewwl_enable_touch(ui.window);
    ewwl_enable_theme(ui.window);
    ewwl_confirm_close(ui.window,1);
    int ready=0,rc=1;
    if(!text_init(a==TERMINAL)) goto done;
    if(files_view()) files_init(argc==3 ? argv[2]:NULL);
    else tools_init();
    while(!ui.quitting) {
        ewwl_event_t e;
        int n=ewwl_poll(ui.window,&e);
        if(n<0) break;
        if(n) {
            if(!ready && e.type==EWWL_FRAME) {
                ready=1;
                klog("DAILY_READY %s\n",keys[a]);
            }
            input(&e);
        }
        if(!files_view()) tools_tick();
        if(ui.dirty && ewwl_ready(ui.window) && draw()<0) break;
        if(!n && ewwl_wait(&ui.window,1,a==TERMINAL ? 35:250)<0) usleep(4000);
    }
    rc=!ui.quitting;
done:
    if(files_view()) files_finish();
    else tools_finish();
    if(ui.g) graph_free(ui.g);
    text_finish();
    ewwl_close(ui.window);
    klog("DAILY_EXIT %s %d\n",keys[a],rc);
    return rc;
}
