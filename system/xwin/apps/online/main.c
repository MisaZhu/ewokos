#include "online.h"

int width,height,dirty=1,editing;
char field[LIMIT],status[112];
graph_t *canvas;
static font_t *font,*cjk;
static ewwl_t *window;
static const page_t *page;
static unsigned token;
static int focused,selected;

void edit(int enabled) {
    editing=enabled;
    selected=enabled && *field;
    if(focused) ewwl_set_input(window,enabled ? ++token:0);
    dirty=1;
}

void label(int x,int y,const char *s,int size,uint32_t color) {
    font_t *face=font;
    for(const unsigned char *p=(const unsigned char*)s;*p;p++)
        if(*p>=128 && cjk) { face=cjk; break; }
    if(face) graph_draw_text_font(canvas,x,y,s,face,size,color);
}
void button(int x,int y,int w,const char *s,uint32_t bg) {
    if(w<18) return;
    graph_fill_round(canvas,x,y,w,42,10,bg);
    label(x+12,y+11,s,15,bg==PLATE ? INK:WHITE);
}
void entry(int x,int y,int w,const char *placeholder,int secret) {
    if(w<20) return;
    graph_fill_round(canvas,x,y,w,42,10,editing ? BLUE:PLATE);
    graph_fill_round(canvas,x+2,y+2,w-4,38,9,selected ? PLATE:WHITE);
    char mask[LIMIT];
    const char *s=field;
    if(secret) {
        memset(mask,'*',strlen(field));
        mask[strlen(field)]=0;
        s=mask;
    }
    int chars=(w-20)/10;
    if((int)strlen(s)>chars) {
        s+=strlen(s)-chars;
        while((*s&0xc0)==0x80) s++;
    }
    label(x+10,y+11,*s ? s:placeholder,15,*s ? INK:MUTED);
}

static void insert(const char *str) {
    if(!editing || !*str || strpbrk(str,"\r\n\t")) return;
    size_t n=strlen(str)+(selected ? 0:strlen(field));
    if(n>=(page==&network ? 64:LIMIT)) return;
    if(selected) *field=0;
    selected=0;
    strcat(field,str);
    dirty=1;
}

static void key(int code,int mods) {
    if(mods&EWWL_CTRL) {
        if(code==30) selected=editing;
        if(code==38 && page!=&network) edit(1);
        if(code==46 && page!=&network) ewwl_copy(window,field);
        if(code==47 && editing) ewwl_paste(window);
    } else if(code==14 && editing) {
        size_t n=strlen(field);
        if(selected) n=0;
        else if(n) while(--n && (field[n]&0xc0)==0x80) {}
        selected=0;
        field[n]=0;
    } else if(code==28 || code==96 || (code==57 && !editing)) page->submit();
    else if(code==1) {
        if(page==&network) memset(field,0,sizeof(field));
        edit(0);
    }
    else if(code==103 || code==108) page->scroll(code==103 ? -1:1);
    else if(code==105 || code==106) page->scroll(code==105 ? -5:5);
    dirty=1;
}

static int run(void) {
    int mapped=0;
    for(;;) {
        ewwl_event_t e;
        int n=ewwl_poll(window,&e);
        if(n<0) return 1;
        if(n) switch(e.type) {
        case EWWL_CLOSE: return 0;
        case EWWL_RESIZE:
            width=e.w; height=e.h;
            if(canvas) graph_free(canvas);
            canvas=graph_new(NULL,width,height);
            if(!canvas) return 1;
            dirty=1;
            break;
        case EWWL_FRAME:
            if(!mapped) klog("ONLINE_READY %s\n",page->name);
            mapped=1;
            break;
        case EWWL_FOCUS:
            focused=e.focus;
            if(focused) ewwl_set_input(window,editing ? ++token:0);
            else if(page==&network) { memset(field,0,sizeof(field)); edit(0); }
            break;
        case EWWL_BUTTON:
        case EWWL_TOUCH_DOWN:
            if(e.type==EWWL_TOUCH_DOWN || (e.down && e.code==272)) {
                if(width>=360 && height>=350) page->tap(e.x,e.y);
                dirty=1;
            }
            break;
        case EWWL_SCROLL:
        case EWWL_AXIS: {
            int amount=e.type==EWWL_SCROLL ? -e.dy_fixed:e.y;
            if(amount) page->scroll(amount<0 ? -1:1);
            dirty=1;
            break;
        }
        case EWWL_KEY:
            if(e.down) key(e.code,e.mods);
            break;
        case EWWL_SOFT_KEY:
            if(e.token==token) key(e.code,0);
            break;
        case EWWL_TEXT:
        case EWWL_PASTE:
            if(focused && e.token==token) insert(e.text);
            break;
        }
        int wait=page->tick(kernel_tic_ms(0));
        if(dirty && canvas && ewwl_ready(window)) {
            graph_clear(canvas,BG);
            graph_fill_rect(canvas,0,0,width,60,INK);
            label(22,15,page->title,22,WHITE);
            if(width>=360 && height>=350) {
                page->paint();
                label(20,height-28,status,14,MUTED);
            } else label(16,75,"Enlarge this window",14,MUTED);
            int rc=ewwl_present(window,canvas->buffer);
            if(rc<0) return 1;
            dirty=rc;
        }
        if(!n && ewwl_wait(&window,1,wait)<0) return 1;
    }
}

int main(int argc,char **argv) {
    if(argc<2 || argc>3) return 1;
    const page_t *all[]={&network,&browser,&media};
    for(int i=0;i<3;i++) if(!strcmp(argv[1],all[i]->name)) page=all[i];
    if(!page) return 1;
    char id[64];
    snprintf(id,sizeof(id),"org.ewokos.%s",page->name);
    window=ewwl_open_app(page->title,720,540,id,getenv("EW_START_TOKEN"));
    if(!window) return 1;
    ewwl_enable_touch(window);
    font=font_new("system",true);
    cjk=font_new("system-cn",false);
    page->start(argc==3 ? argv[2]:NULL);
    int rc=run();
    ewwl_close(window);
    page->finish();
    if(canvas) graph_free(canvas);
    if(font) font_free(font);
    if(cjk) font_free(cjk);
    klog("ONLINE_EXIT %s %d\n",page->name,rc);
    return rc;
}
