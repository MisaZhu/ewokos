#pragma once
#include "p17.h"
#include <string.h>

/* One action table for native help, keyboard dispatch, ewctl and tests.
 * Keep legacy workspace digits, WM navigation, IME and secure keys reserved. */
typedef struct { const char *name,*en,*zh,*chord; } shortcut_t;
static const shortcut_t shortcuts[P17_ACTION_LIMIT]={
    [P17_TERMINAL]={"terminal","Open terminal","打开终端","Alt+Enter"},
    [P17_EDITOR]={"editor","Open editor","打开编辑器","Alt+E"},
    [P17_NEW_TERMINAL]={"new-terminal","New terminal window","新建终端窗口","Alt+Shift+Enter"},
    [P17_SHRINK]={"shrink","Move divider left","分隔线向左","Alt+Minus"},
    [P17_GROW]={"grow","Move divider right","分隔线向右","Alt+Equal"},
    [P17_PREV]={"prev","Previous workspace","上一工作区","Alt+PageUp"},
    [P17_NEXT]={"next","Next workspace","下一工作区","Alt+PageDown"},
    [P17_SMART]={"smart","Smart tiling","智能平铺","Alt+I"},
    [P17_DESKTOP]={"desktop","Desktop mode","桌面模式","Ctrl+Alt+D"},
    [P17_TABLET]={"tablet","Tablet mode","平板模式","Ctrl+Alt+T"},
    [P17_HYBRID]={"hybrid","Hybrid mode","混合模式","Ctrl+Alt+H"},
    [P17_TITLES]={"titles","Toggle tiled titles","显示或隐藏平铺标题","Ctrl+Alt+B"},
    [P17_FLOAT]={"float","Toggle floating","切换浮动","Alt+T"},
    [P17_CYCLE]={"cycle","Switch windows","切换窗口","Alt+Tab"},
    [P17_CLOSE]={"close","Close window","关闭窗口","Alt+F4"},
    [P17_DOCK]={"dock","Reveal Dock","显示程序坞","Alt+B"},
    [P17_LAUNCHER]={"launcher","Apps and commands","应用与命令","Alt+Space"},
    [P17_OVERVIEW]={"overview","Overview","总览","Alt+O"},
    [P17_SHOW_DESKTOP]={"show-desktop","Show desktop","显示桌面","Alt+D"},
    [P17_NOTICES]={"notices","Notifications","通知中心","Alt+N"},
    [P17_CONTROL]={"control","Control center","控制中心","Alt+C"},
    [P17_KEYBOARD]={"keyboard","Toggle keyboard","切换软键盘","Ctrl+Alt+K"},
    [P17_RELOAD]={"reload","Reload shortcuts","重新加载快捷键","Ctrl+Alt+R"},
    [P17_HELP]={"help","Shortcut guide","快捷键帮助","Alt+F1"}
};
enum { CHORD_MAX=32 };
typedef struct { unsigned key; char text[CHORD_MAX]; } binding_t;
typedef struct { binding_t map[P17_ACTION_LIMIT]; } keymap_t;
static inline int shortcut_id(const char *name) {
    for(int i=1;i<P17_ACTION_LIMIT;i++) if(!strcmp(shortcuts[i].name,name)) return i;
    return 0;
}

static inline unsigned chord(const char *s) {
    static const struct { const char *name; unsigned value; } modifiers[]={
        {"Shift+",1},{"Ctrl+",4},{"Alt+",8},{"Super+",64}};
    static const struct { const char *name; unsigned value; } keys[]={
        {"Enter",28},{"Space",57},{"Tab",15},{"Minus",12},{"Equal",13},
        {"PageUp",104},{"PageDown",109},{"F1",59},{"F4",62},{"F12",88}};
    static const unsigned char codes[]={30,48,46,32,18,33,34,35,23,36,37,38,50,
                                        49,24,25,16,19,31,20,22,47,17,45,21,44};
    unsigned mods=0,code=0;
    while(strchr(s,'+')) {
        unsigned i=0;
        while(i<4 && strncmp(s,modifiers[i].name,strlen(modifiers[i].name))) i++;
        if(i==4 || (mods&modifiers[i].value)) return 0;
        mods|=modifiers[i].value;
        s+=strlen(modifiers[i].name);
    }
    if(!(mods&(8|64))) return 0;
    if(*s>='A' && *s<='Z' && !s[1]) code=codes[*s-'A'];
    else for(unsigned i=0;i<sizeof(keys)/sizeof(keys[0]);i++)
        if(!strcmp(keys[i].name,s)) code=keys[i].value;
    if(!code || ((mods&64) && code==38)) return 0;
    if((mods&12)==12 && (code==31 || code==38 || code==57)) return 0;
    if((mods&8) && (code==38 || code==36 || code==25 ||
       ((code==37 || code==35) && !(mods&4)))) return 0;
    return mods*256+code;
}

static inline void shortcut_defaults(keymap_t *m) {
    memset(m,0,sizeof(*m));
    for(int i=1;i<P17_ACTION_LIMIT;i++) {
        strcpy(m->map[i].text,shortcuts[i].chord);
        m->map[i].key=chord(m->map[i].text);
    }
}
static inline const char *shortcut_space(const char *s) {
    while(*s==' ' || *s=='\n' || *s=='\t' || *s=='\r') s++;
    return s;
}
static inline const char *shortcut_string(const char *s,char *dest) {
    s=shortcut_space(s);
    if(*s++!='"') return NULL;
    int n=0;
    while(*s!='"') {
        if(*s<'!' || *s>'~' || *s=='\\' || n>=CHORD_MAX-1) return NULL;
        dest[n++]=*s++;
    }
    dest[n]=0;
    return shortcut_space(s+1);
}
/* Flat JSON of action to chord. Parse into a private draft then check the
 * final map, so swapping two keys does not cause an intermediate conflict. */
static inline int shortcut_parse(const char *s,keymap_t *m,int *first,int *second) {
    unsigned seen=0;
    *first=*second=0;
    s=shortcut_space(s);
    if(*s++!='{') return 0;
    s=shortcut_space(s);
    if(*s!='}') for(;;) {
        char name[CHORD_MAX];
        s=shortcut_string(s,name);
        if(!s || *s++!=':') return 0;
        int id=shortcut_id(name);
        if(!id || (seen&(1u<<id))) return 0;
        seen|=1u<<id;
        binding_t *b=&m->map[id];
        s=shortcut_string(s,b->text);
        if(!s) return 0;
        b->key=chord(b->text);
        if(!b->key && strcmp(b->text,"None")) { *first=id; return 0; }
        if(*s!=',') break;
        s++;
    }
    if(*s!='}' || *shortcut_space(s+1)) return 0;
    for(int i=1;i<P17_ACTION_LIMIT;i++) for(int j=1;j<i;j++)
        if(m->map[i].key && m->map[i].key==m->map[j].key) {
            *first=i; *second=j; return 0;
        }
    return 1;
}
void p17_bindings(keymap_t *out);
