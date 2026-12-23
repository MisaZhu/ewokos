#include "state.h"
#include "shell.h"
#include <ewoksys/proc.h>
#include <font/font.h>
#include <graph/graph_png.h>
#include <stdio.h>
#include <stdlib.h>

static graph_t *wall,*icons[2],*logo;
static font_t *font,*chinese;
static int menu,pressed,ime,offset;
static char composition[25];
static const char *choices="";
static const char *const labels[]={"Notes","Calculator"};
static const struct { const char *key,*value; } table[]={
#include "../xapps/Pinyin.inc"
};
static const struct { const char *key,*value; } phrases[]={
    {"nihao","你好"},{"shijie","世界"},{"zhongwen","中文"},{"shuru","输入"},
    {"shurufa","输入法"},{"ceshi","测试"},{"zhuomian","桌面"},{"biji","笔记"},
    {"zhongguo","中国"},{"nihaoshijie","你好世界"},{"xiexie","谢谢"}
};
static int phrase;
static const char letters[128] = {
    [16]='q','w','e','r','t','y','u','i','o','p',
    [30]='a','s','d','f','g','h','j','k','l',
    [44]='z','x','c','v','b','n','m'
};

static void lookup(void) {
    choices="";
    phrase=offset=0;
    for(unsigned i=0;i<sizeof(phrases)/sizeof(*phrases);i++)
        if(!strcmp(phrases[i].key,composition)) {
            choices=phrases[i].value;
            phrase=1;
            break;
        }
    if(!phrase)
        for(unsigned i=0;i<sizeof(table)/sizeof(*table);i++)
            if(!strcmp(table[i].key,composition)) { choices=table[i].value; break; }
    if(focus && focus->id[EW_TEXT]) text_preedit(focus,composition);
    redraw=1;
}

static graph_t *icon(const char *path,int size) {
    graph_t *src=png_image_new(path);
    if(!src) return NULL;
    graph_t *dst=graph_scale_fitf(src,size,size);
    if(src!=dst) graph_free(src);
    return dst;
}

void shell_init(void) {
    if(!shell_enabled()) return;
    font=font_new("system",true);
    chinese=font_new("system-cn",false);
    logo=icon("/usr/system/icons/ewok.png",26);
    icons[0]=icon("/usr/x/themes/misawm/xread/icon.png",44);
    icons[1]=icon("/usr/x/themes/misawm/calculator/icon.png",44);
    graph_t *src=png_image_new("/usr/x/themes/misawm/xwm/dawn.png");
    if(!src) src=png_image_new("/usr/system/images/wallpapers/wallpaper1.png");
    if(src) {
        wall=graph_new(NULL,desktop_w,desktop_h);
        if(wall) {
            int w=src->w,h=src->h;
            if(w*desktop_h>h*desktop_w) w=h*desktop_w/desktop_h;
            else h=w*desktop_h/desktop_w;
            graph_blt_fit_cpu(src,(src->w-w)/2,(src->h-h)/2,w,h,wall,0,0,desktop_w,desktop_h);
        }
        graph_free(src);
    }
    redraw=1;
    klog("SHELL_READY %dx%d\n",desktop_w,desktop_h);
}

void shell_finish(void) {
    if(wall) graph_free(wall);
    if(logo) graph_free(logo);
    for(int i=0;i<2;i++) if(icons[i]) graph_free(icons[i]);
    if(chinese) font_free(chinese);
    if(font) font_free(font);
}

static peer_t *find_app(int i) {
    for(unsigned j=0;j<CLIENTS;j++)
        if(clients[j].pixels && !strcmp(clients[j].title,labels[i]))
            return &clients[j].peer;
    return NULL;
}

void native_child_close(void);
void server_child_close(void);
static void launch(int app) {
    menu=0;
    redraw=1;
    peer_t *p=find_app(app);
    if(p) { set_focus(p); return; }
    int pid=fork();
    if(!pid) {
        proc_detach();
#ifndef EWWAYD_LEGACY
        if(native_mode) native_child_close();
#endif
        input_child_close();
        server_child_close();
#ifdef EWWAYD_GK_NATIVE
        proc_exec(app ? "/home/misa/wlnative/ewwayd app calc":
                        "/home/misa/wlnative/ewwayd app notes");
#else
        if(gk_mode) proc_exec(app ? "/home/misa/wlp3e890/ewwayd app calc":
                                       "/home/misa/wlp3e890/ewwayd app notes");
        else proc_exec(app ? "/apps/ewwayd/ewwayd app calc":"/apps/ewwayd/ewwayd app notes");
#endif
        klog("SHELL_EXEC_FAIL\n");
        exit(1);
    }
    if(pid<0) klog("SHELL_FORK_FAIL\n");
}

static void label(graph_t *g,int x,int y,const char *s,int size,word color) {
    font_t *face=font;
    for(const unsigned char *c=(const unsigned char *)s; *c; c++)
        if(*c>=128 && chinese) { face=chinese; break; }
    if(face) graph_draw_text_font(g,x,y,s,face,size,color);
}
static void image(graph_t *g,int x,int y,graph_t *src) {
    if(src) graph_blt_alpha_cpu(src,0,0,src->w,src->h,g,x,y,src->w,src->h,255);
}

void shell_background(graph_t *g) {
    if(wall && g->w==wall->w && g->h==wall->h)
        memcpy(g->buffer,wall->buffer,g->w*g->h*4);
    else graph_clear(g,0xff183552);
}

void shell_paint(graph_t *g) {
    const word ink=0xff1e3049,muted=0xff66758a,paper=0xfff7f9fc;
    int mid=g->w/2,base=g->h-50;
    graph_fill_rect(g,0,0,g->w,40,0xff152539);
    image(g,16,7,logo);
    label(g,50,9,"EwokOS",17,0xffffffff);
    label(g,150,10,"Applications",15,0xffc9d6e7);
    label(g,g->w-235,10,ime ? "Pinyin":"ABC",15,0xff8bdccd);
    label(g,g->w-120,10,"Wayland",15,0xffe9edf6);
    graph_fill_round(g,mid-80,base-31,160,72,24,0x340b1727);
    graph_fill_round(g,mid-80,base-35,160,72,24,paper);
    for(int i=0;i<2;i++) {
        int x=mid-35+i*70;
        peer_t *p=find_app(i);
        if(!icons[i]) label(g,x-20,base-8,i ? "Calc":"Notes",14,ink);
        image(g,x-22,base-24,icons[i]);
        if(p) graph_fill_round(g,x-8,base+24,16,4,2,p==focus ? 0xff246bd3:muted);
    }
    if(menu) {
        graph_fill_round(g,13,52,296,196,16,0x440b1727);
        graph_fill_round(g,12,48,296,196,16,paper);
        label(g,32,62,"APPLICATIONS",13,muted);
        for(int i=0;i<2;i++) {
            int y=92+i*54;
            image(g,30,y,icons[i]);
            label(g,88,y+10,labels[i],17,ink);
            label(g,254,y+12,i ? "F3":"F2",14,muted);
        }
        label(g,32,207,"Alt + Tab     Switch windows",14,muted);
    }
    if(*composition) {
        int x=mid-216,y=base-130;
        graph_fill_round(g,x,y,432,82,14,0xff152539);
        label(g,x+16,y+9,composition,19,0xff8bdccd);
        if(phrase) label(g,x+16,y+42,choices,20,0xffffffff);
        else for(int i=0;i<6 && offset+3*i<(int)strlen(choices);i++) {
            char item[8]={'1'+i,' ',0};
            memcpy(item+2,choices+offset+3*i,3);
            label(g,x+16+i*68,y+42,item,19,0xffffffff);
        }
    }
}

int shell_mouse(int x,int y,int down) {
    if(pressed) { if(down<0) pressed=0; return 1; }
    if(down<=0) return 0;
#if defined(EWWAYD_LEGACY) || defined(EWWAYD_GK_NATIVE)
    if(y>=0 && y<40 && x>=desktop_w-248 && x<desktop_w-140) {
        shell_key(57,1,4);
    } else if(y>=0 && y<40 && x>=0 && x<270) {
#else
    if(y<40 && x<270) {
#endif
        menu=!menu;
        klog("SHELL_MENU %d\n",menu);
    } else if(menu) {
        menu=0;
        if(x>=12 && x<308 && y>=92 && y<200) launch((y-92)/54);
#if defined(EWWAYD_LEGACY) || defined(EWWAYD_GK_NATIVE)
        else if(x>=12 && x<308 && y>=200 && y<244) shell_cycle();
#endif
    } else if(y>=desktop_h-85 && y<desktop_h-13 &&
              x>=desktop_w/2-80 && x<desktop_w/2+80) launch(x>=desktop_w/2);
    else return 0;
    redraw=pressed=1;
    return 1;
}

void shell_focus(peer_t *p) {
    (void)p;
    composition[0]=0;
    menu=0;
    redraw=1;
}

int shell_key(unsigned code,int down,unsigned mods) {
    if(!shell_enabled() || !down) return 0;
    if((mods&8) && code==15) { shell_cycle(); return 1; }
    if(code==60 || code==61) { launch(code-60); return 1; }
    if(code==1 && menu) { menu=0; redraw=1; return 1; }
    if((mods&4) && code==57) {
        ime=!ime;
        composition[0]=0;
        lookup();
        klog("IME_MODE %d\n",ime);
        return 1;
    }
    if(!ime || !focus || !focus->id[EW_TEXT] || (mods&(4|8|64))) return 0;
    size_t len=strlen(composition);
    if(code<128 && letters[code]) {
        if(len+1<sizeof(composition)) {
            composition[len]=letters[code];
            composition[len+1]=0;
        }
    } else if(!len) return 0;
    else if(code==14) composition[len-1]=0;
    else if(code==1) composition[0]=0;
    else if(code==12 || code==13) {
        if(code==12 && offset>=18) offset-=18;
        if(code==13 && !phrase && offset+18<(int)strlen(choices)) offset+=18;
        redraw=1;
        return 1;
    } else if(code==57 || code==28 || (code>=2 && code<=7)) {
        int i=code>=2 && code<=7 ? code-2:0;
        char han[4]={0};
        const char *s=composition;
        if(code!=28 && *choices) {
            if(phrase && !i) s=choices;
            else if(!phrase && offset+i*3<(int)strlen(choices)) {
                memcpy(han,choices+offset+i*3,3);
                s=han;
            } else return 1;
        }
        text_commit(focus,s);
        klog("IME_COMMIT\n");
        composition[0]=0;
    } else return 0;
    lookup();
    return 1;
}
