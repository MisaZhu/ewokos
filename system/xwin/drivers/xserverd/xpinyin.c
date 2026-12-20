#include "xpinyin.h"
#include "xwin.h"
#include <font/font.h>
#include <ewoksys/keydef.h>
#include <string.h>
#include <stdio.h>

/* Composition belongs to the focused X client. Only committed Unicode
 * scalars are sent to it. No candidate window can grab the focus. */
static const struct { const char *key, *chars; } table[] = {
#include "../../apps/xapps/Pinyin.inc"
};
static const struct { const char *key, *text; } phrases[] = {
    {"nihao","你好"},{"shijie","世界"},{"zhongwen","中文"},{"shuru","输入"},
    {"shurufa","输入法"},{"wenjian","文件"},{"wenjianjia","文件夹"},
    {"wenjianguanliqi","文件管理器"},{"tupian","图片"},{"ceshi","测试"},
    {"zhongduan","终端"},{"zhuomian","桌面"},{"yingyong","应用"},
    {"sousuo","搜索"},{"shezhi","设置"},{"xitong","系统"},{"baogao","报告"},
    {"zhongguo","中国"},{"gongzuo","工作"},{"biji","笔记"},{"xiexie","谢谢"},
    {"jisuanqi","计算器"},{"rili","日历"},{"shizhong","时钟"},{"yinyue","音乐"},
    {"ziti","字体"},{"wangluo","网络"},{"lanya","蓝牙"},{"zhuti","主题"}
};

static bool enabled;
static bool swallowed[256];
static char spelling[25];
static int offset;
static const char *choices="";
static bool phrase;
static unsigned consumed;

void pinyin_cancel(x_t* x) {
    if(*spelling) x_dirty(x,x->current_display);
    spelling[0]=0;
    offset=0;
    choices="";
    phrase=false;
}

static void lookup(void) {
    offset=0;
    phrase=false;
    consumed=strlen(spelling);
    choices="";
    for(unsigned i=0;i<sizeof(table)/sizeof(table[0]);i++)
        if(!strcmp(spelling,table[i].key)) {
            choices=table[i].chars;
            return;
        }
    for(unsigned i=0;i<sizeof(phrases)/sizeof(phrases[0]);i++)
        if(!strcmp(spelling,phrases[i].key)) {
            choices=phrases[i].text;
            phrase=true;
            return;
        }
    /* Work backward, keeping the longest valid first syllable whose
     * suffix can also be segmented. This handles arbitrary full pinyin
     * without assuming that every combination is in the phrase list. */
    bool valid[sizeof(spelling)]={0};
    int length=strlen(spelling);
    valid[length]=true;
    for(int start=length-1;start>=0;--start) {
        for(unsigned j=0;j<sizeof(table)/sizeof(table[0]);++j) {
            int n=strlen(table[j].key);
            if(start+n>length || !valid[start+n] ||
               strncmp(spelling+start,table[j].key,n)) continue;
            if(start==0 && (!valid[start] || (unsigned)n>consumed)) {
                choices=table[j].chars;
                consumed=n;
            }
            valid[start]=true;
        }
    }
}

static void commit(x_t* x,int index) {
    int i=offset+index*3, length=strlen(choices);
    if(i>=length || (phrase && index)) return;
    /* The offline table contains only three-byte BMP Han characters. */
    const unsigned char* p=(const unsigned char*)choices+i;
    do {
        xevent_t e={0};
        e.type=XEVT_IM;
        e.state=XIM_STATE_PRESS;
        e.value.im.value=((p[0]&15)<<12)|((p[1]&63)<<6)|(p[2]&63);
        x_push_event(x,x->win_focus,&e);
        p+=3;
    } while(phrase && *p);
    memmove(spelling, spelling+consumed, strlen(spelling)-consumed+1);
    lookup();
}

bool pinyin_key(x_t* x,xevent_t* ev) {
    int key=ev->value.im.key_code;
    if(key<=0 || key>=256) return false;
    if(ev->state!=XIM_STATE_PRESS) {
        bool eaten=swallowed[key];
        swallowed[key]=false;
        return eaten;
    }
    if(key==' ' && x->shortcut_alt && !x->shortcut_ctrl) {
        if(!swallowed[key]) {
            enabled=!enabled;
            pinyin_cancel(x);
        }
    } else {
        if(!enabled || !x->win_focus || x->shortcut_ctrl || x->shortcut_alt) return false;
        size_t n=strlen(spelling);
        if(key>='a' && key<='z') {
            if(n+1<sizeof(spelling)) {
                spelling[n]=key;
                spelling[n+1]=0;
                lookup();
            }
        } else if(!n) return false;
        else if(key==KEY_ESC) pinyin_cancel(x);
        else if(key==KEY_BACKSPACE || key==CONSOLE_LEFT) {
            spelling[n-1]=0;
            lookup();
        } else if(key=='-' || key==KEY_LEFT) {
            if(offset>=15) offset-=15;
        } else if(key=='=' || key==KEY_RIGHT) {
            if(!phrase && offset+15<(int)strlen(choices)) offset+=15;
        } else if(key==' ' || key==KEY_ENTER || key==10 || (key>='1' && key<='5'))
            commit(x,key>='1' && key<='5'?key-'1':0);
        else if(key==KEY_LSHIFT || key==KEY_RSHIFT) return false;
        else if(key==KEY_TAB) {
            pinyin_cancel(x);
            return false;
        }
    }
    swallowed[key]=true;
    x_dirty(x,x->current_display);
    return true;
}

/* Overlay after compositing. Repaint an opaque rectangular strip to avoid
 * blending the same pixels twice on incremental repaints. */
void pinyin_draw(x_t* x,graph_t* g) {
    static font_t* font;
    if(!enabled) return;
    if(!font) font=font_new("system-cn",false);
    if(!font) return;
    int size=g->w>=1800?24:16, h=size*2;
    int left=(g->w-26*size)/2;
    if(left<0) left=0;
    int y=x_work_area(x,x->current_display).y+size/2;
    int width=*spelling?32*size:3*size;
    if(width>g->w) width=g->w;
    if(!*spelling) left=(g->w-width)/2;
    graph_set(g,left,y,width,h,0xff172642);
    graph_set(g,left,y+h-2,width,2,0xff71b7ff);
    char line[160];
    snprintf(line,sizeof(line),"中  %s",spelling);
    int len=strlen(line);
    if(phrase) snprintf(line+len,sizeof(line)-len,"   1 %s",choices);
    else for(int j=0;j<5 && choices[offset+3*j];++j) {
        len=strlen(line);
        snprintf(line+len,sizeof(line)-len,"   %d %.3s",j+1,choices+offset+3*j);
    }
    graph_draw_text_font(g,left+size/2,y+size/3,line,font,size,0xffffffff);
}
