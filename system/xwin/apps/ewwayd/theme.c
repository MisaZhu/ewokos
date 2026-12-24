#include "theme.h"
#include "plugin-assets.h"
#include "prefs.h"
#ifndef EW_PREFS_HOST_TEST
#include "state.h"
#include "shell.h"
#include "panel.h"
#endif

/* Aligned with ew_theme_t. Selector names and resource indexes form a
 * closed vocabulary. No external files are opened by the parser. */
static const char *const theme_names[]=EW_THEME_NAMES;
static const ew_theme_t palettes[EW_THEME_COUNT]={
    {EW_DEFAULT,0,0xfff6f8fc,0xffe4ebf5,0xff172841,0xff50637c,0xff2462be,0xffffffff,0xff1d58ac,0xffc6d4e6,
     0xff111b2b,0xffe0ebfb,0xff75ddbc,0xff2462be,0xffffffff,0xff172841,8,9,64,0,0,0,0},
    {EW_ENDOR,0,0xfffaf6e9,0xffe5ebd7,0xff19332a,0xff445b4d,0xff136246,0xffffffff,0xff8d4a19,0xffa0b89b,
     0xff10251f,0xffe9f2ce,0xffffcc75,0xff165d43,0xfffffbef,0xff1b3429,10,12,72,1,0,0,0},
    {EW_DARK,1,0xff192b40,0xff293f59,0xfff1f6ff,0xffb1c6dd,0xff87bdff,0xff0e2338,0xff8cd6ff,0xff58738c,
     0xff091327,0xffcee7ff,0xfff8c379,0xff87bdff,0xff122237,0xfff1f6ff,8,10,110,0,1,0,0},
    {EW_CONTRAST,1,0xff000000,0xff121212,0xffffffff,0xffeeeeee,0xffffff00,0xff000000,0xff00ffff,0xffffffff,
     0xff000000,0xffffffff,0xff00ffff,0xffffff00,0xff000000,0xffffffff,12,0,0,1,2,1,0}
};

struct field { const char *name; unsigned offset,min,max; };
#define TOKEN(f,a,b) {#f,offsetof(ew_theme_t,f),a,b}
#define COLOR(f) TOKEN(f,0,0)
static const struct field fields[]={
    COLOR(bg),COLOR(surface),COLOR(ink),COLOR(muted),COLOR(accent),COLOR(on_accent),
    COLOR(focus),COLOR(border),COLOR(terminal_bg),COLOR(terminal_fg),COLOR(cursor),
    COLOR(selection),COLOR(editor_bg),COLOR(editor_fg),
    TOKEN(gap,4,16),TOKEN(radius,0,18),TOKEN(shadow,0,255),
    TOKEN(icons,0,1),TOKEN(wallpaper,0,2),TOKEN(font,0,1)
};
enum { COUNT=sizeof(fields)/sizeof(fields[0]), LIMIT=1024 };
typedef struct { unsigned id,mask,value[COUNT]; } config_t;
static config_t defaults,saved;
static ew_theme_t active;
static unsigned revision,plugin_color;
static char data[LIMIT+1],check[LIMIT+1],dir[128];
static const char *file="theme.json",*backup="theme.last.json";

/* WCAG relative luminance in 1/10000 units. Generated from the sRGB
 * transfer function so the compositor has no floating-point dependency. */
static unsigned luminance(unsigned color) {
    static const unsigned short linear[256]={
        0,3,6,9,12,15,18,21,24,27,30,33,37,40,44,48,
        52,56,60,65,70,75,80,86,91,97,103,110,116,123,130,137,
        144,152,160,168,176,185,194,203,212,222,232,242,252,262,273,284,
        296,307,319,331,343,356,369,382,395,409,423,437,452,467,482,497,
        513,529,545,561,578,595,612,630,648,666,685,704,723,742,762,782,
        802,823,844,865,887,908,931,953,976,999,1022,1046,1070,1095,1119,1144,
        1170,1195,1221,1248,1274,1301,1329,1356,1384,1413,1441,1470,1500,1529,1559,1590,
        1620,1651,1683,1714,1746,1779,1812,1845,1878,1912,1946,1981,2016,2051,2086,2122,
        2159,2195,2232,2270,2307,2346,2384,2423,2462,2502,2542,2582,2623,2664,2705,2747,
        2789,2831,2874,2918,2961,3005,3050,3095,3140,3185,3231,3278,3325,3372,3419,3467,
        3515,3564,3613,3663,3712,3763,3813,3864,3916,3968,4020,4072,4125,4179,4233,4287,
        4342,4397,4452,4508,4564,4621,4678,4735,4793,4851,4910,4969,5029,5089,5149,5210,
        5271,5333,5395,5457,5520,5583,5647,5711,5776,5841,5906,5972,6038,6105,6172,6240,
        6308,6376,6445,6514,6584,6654,6724,6795,6867,6939,7011,7084,7157,7231,7305,7379,
        7454,7529,7605,7682,7758,7835,7913,7991,8070,8148,8228,8308,8388,8469,8550,8632,
        8714,8796,8879,8963,9047,9131,9216,9301,9387,9473,9560,9647,9734,9823,9911,10000,
    };
    return (2126*linear[(color>>16)&255]+7152*linear[(color>>8)&255]+722*linear[color&255])/10000;
}

static int contrast(unsigned a,unsigned b,unsigned tenths) {
    unsigned x=luminance(a)+500,y=luminance(b)+500;
    return (x>y ? x:y)*10>=(x>y ? y:x)*tenths;
}

static int resolve(const config_t *cfg,ew_theme_t *t) {
    if(cfg->id>=EW_THEME_COUNT) return 0;
    *t=palettes[cfg->id];
    for(unsigned i=0;i<COUNT;i++) {
        const config_t *source=cfg->mask&(1u<<i) ? cfg:&defaults;
        if(source->mask&(1u<<i))
            memcpy((char*)t+fields[i].offset,&source->value[i],sizeof(unsigned));
    }
    return contrast(t->ink,t->bg,45) && contrast(t->ink,t->surface,45) &&
           contrast(t->muted,t->bg,45) && contrast(t->muted,t->surface,45) &&
           contrast(t->focus,t->bg,30) && contrast(t->on_accent,t->accent,45) &&
           contrast(t->on_accent,t->selection,45) && contrast(t->selection,t->bg,30) &&
           contrast(t->selection,t->editor_bg,30) && contrast(t->focus,t->editor_bg,30) &&
           contrast(t->accent,t->bg,30) &&
           contrast(t->terminal_fg,t->terminal_bg,45) && contrast(t->cursor,t->terminal_bg,30) &&
           contrast(t->editor_fg,t->editor_bg,45);
}

/* The supported JSON subset is one flat object. Only exact ASCII keys,
 * #RRGGBB strings and bounded unsigned integers are accepted. */
static const char *space(const char *p) {
    while(*p==' ' || *p=='\t' || *p=='\n' || *p=='\r') p++;
    return p;
}

static int quoted(const char **p,const char *s) {
    size_t n=strlen(s);
    if(**p!='"' || strncmp(*p+1,s,n) || (*p)[n+1]!='"') return 0;
    *p+=n+2;
    return 1;
}

static int color(const char **in,unsigned *out) {
    const char *p=*in;
    if(*p++!='"' || *p++!='#') return 0;
    unsigned v=0;
    for(int i=0;i<6;i++) {
        int c=*p++;
        if(c>='0' && c<='9') v=v*16+c-'0';
        else if(c>='a' && c<='f') v=v*16+c-'a'+10;
        else if(c>='A' && c<='F') v=v*16+c-'A'+10;
        else return 0;
    }
    if(*p++!='"') return 0;
    *in=p;
    *out=0xff000000|v;
    return 1;
}

static int parse(const char *p,config_t *cfg) {
    unsigned seen=0;
    p=space(p);
    if(*p++!='{') return 0;
    p=space(p);
    if(*p!='}') for(;;) {
        unsigned i=0;
        while(i<COUNT && !quoted(&p,fields[i].name)) i++;
        if(i==COUNT && !quoted(&p,"theme")) return 0;
        if(seen&(1u<<i)) return 0;
        seen|=1u<<i;
        p=space(p);
        if(*p++!=':') return 0;
        p=space(p);
        if(i==COUNT) {
            unsigned id=0;
            while(id<EW_THEME_COUNT && !quoted(&p,theme_names[id])) id++;
            if(id==EW_THEME_COUNT) return 0;
            cfg->id=id;
        } else {
            unsigned v=0;
            if(fields[i].max) {
                if(*p<'0' || *p>'9' || (*p=='0' && p[1]>='0' && p[1]<='9')) return 0;
                while(*p>='0' && *p<='9') {
                    v=v*10+*p++-'0';
                    if(v>fields[i].max) return 0;
                }
                if(v<fields[i].min) return 0;
            } else if(!color(&p,&v)) return 0;
            cfg->mask|=1u<<i;
            cfg->value[i]=v;
        }
        p=space(p);
        if(*p!=',') break;
        p=space(p+1);
    }
    return *p=='}' && !*space(p+1);
}

static int format(const config_t *cfg) {
    static const char hex[]="0123456789abcdef";
    int n=snprintf(data,LIMIT,"{\"theme\":\"%s\"",theme_names[cfg->id]);
    for(unsigned i=0;i<COUNT;i++) if(cfg->mask&(1u<<i)) {
        if(n<1 || n>LIMIT-64) return 0;
        unsigned v=cfg->value[i];
        if(fields[i].max) n+=snprintf(data+n,LIMIT-n,",\"%s\":%u",fields[i].name,v);
        else {
            char text[7]={0};
            for(int j=5;j>=0;j--,v>>=4) text[j]=hex[v&15];
            n+=snprintf(data+n,LIMIT-n,",\"%s\":\"#%s\"",fields[i].name,text);
        }
    }
    if(n<1 || n>LIMIT-3) return 0;
    strcpy(data+n,"}\n");
    return n+2;
}

static int folder(int create) {
    session_info_t user;
    struct stat st;
    if(!prefs_home(&user)) return 0;
    int n=snprintf(dir,sizeof(dir),"%s/.config",user.home);
    if(n<1 || n>(int)sizeof(dir)-16) return 0;
    for(int i=0;i<2;i++) {
        if(i) strcpy(dir+n,"/ewdesktop");
        if(lstat(dir,&st) && create && mkdir(dir,0700)) return 0;
        if(lstat(dir,&st) || !S_ISDIR(st.st_mode) || st.st_uid!=getuid()) return 0;
    }
    return 1;
}

/* Absent is zero, malformed is negative. Never open a special file. */
static int read_config(const char *path,char *out,uid_t uid) {
    struct stat st;
    if(lstat(path,&st)) return 0;
    if(!S_ISREG(st.st_mode) || st.st_uid!=uid || st.st_size<2 || st.st_size>LIMIT) return -1;
    int fd=open(path,O_RDONLY|O_NONBLOCK);
    if(fd<0) return -1;
    int n=read(fd,out,LIMIT+1);
    close(fd);
    if(n!=st.st_size || n>LIMIT || memchr(out,0,n)) return -1;
    out[n]=0;
    return n;
}

static int load(const char *name,config_t *cfg) {
    char path[160];
    int system=name[0]=='/';
    if(system) strcpy(path,name);
    else snprintf(path,sizeof(path),"%s/%s",dir,name);
    int n=read_config(path,data,system ? 0:getuid());
    if(n<=0) return n;
    config_t c=*cfg;
    ew_theme_t t;
    if(!parse(data,&c) || !resolve(&c,&t)) return -1;
    *cfg=c;
    return 1;
}

static int store(const char *name,int n) {
    char path[160];
    struct stat st;
    snprintf(path,sizeof(path),"%s/%s",dir,name);
    int create=lstat(path,&st)!=0;
    if(!create && (!S_ISREG(st.st_mode) || st.st_uid!=getuid())) return 0;
    int fd=open(path,O_WRONLY|O_NONBLOCK|(create ? O_CREAT|O_EXCL:O_TRUNC),0600);
    if(fd<0) return 0;
    int wrote=write(fd,data,n);
    close(fd);
    return wrote==n && read_config(path,check,getuid())==n && !memcmp(data,check,n);
}

/* EwokOS rename copies then unlinks. Before replacing the primary retain
 * the committed (never preview) snapshot and verify the staged bytes.
 * A torn primary is ignored on login in favour of the validated backup. */
static int persist(const config_t *cfg) {
    if(!folder(1)) return 0;
    int n=format(&saved);
    if(!n || !store(backup,n)) return 0;
    n=format(cfg);
    if(!n || !store("theme.next.json",n) || !store(file,n)) return 0;
    char path[160];
    snprintf(path,sizeof(path),"%s/theme.next.json",dir);
    unlink(path);
    store(backup,n);
    return 1;
}

const ew_theme_t *theme_current(void) { return revision ? &active:&palettes[0]; }
unsigned theme_revision(void) { return revision ? revision:1; }
unsigned theme_saved_dark(void) { return palettes[saved.id].dark; }

void theme_init(int dark) {
    defaults=(config_t){.id=dark ? EW_DARK:EW_DEFAULT};
    load("/usr/share/ewdesktop/defaults/theme.json",&defaults);
    saved=(config_t){.id=defaults.id};
    int status=0;
    if(folder(0)) {
        status=load(file,&saved);
        if(status<=0) load(backup,&saved);
    }
    resolve(&saved,&active);
    plugin_color=0;
    revision=1;
    klog("P16_INIT theme=%s config=%d\n",theme_names[active.id],status);
}

static int publish_theme(ew_theme_t t) {
    if(!memcmp(&t,&active,sizeof(t))) return 1;
    int changed=t.dark!=active.dark;
    active=t;
    if(!++revision) revision=1;
    panel_theme(t.dark);
    shell_theme_refresh();
    redraw=1;
    if(changed) klog("SHELL_DARK %d\n",t.dark);
    klog("P16_THEME theme=%s preview=%u revision=%u\n",theme_names[t.id],t.preview,revision);
    return 1;
}

/* Derive a P16 theme without mutating the user's saved palette or previews.
 * Prefer the saved colours when they support the accent. Otherwise use the
 * light or dark preset with sufficient contrast, including editor selection. */
static int layer(unsigned accent,ew_theme_t *t) {
    if(!resolve(&saved,t)) return 0;
    if(!accent) return 1;
    unsigned fg=contrast(0xffffffff,accent,45) ? 0xffffffff:0xff000000;
    for(int i=0;i<3;i++) {
        if(i) *t=palettes[i==1 ? EW_DEFAULT:EW_DARK];
        if(contrast(accent,t->bg,30) && contrast(accent,t->editor_bg,30) &&
           contrast(fg,accent,45)) {
            t->selection=t->accent=t->focus=accent;
            t->on_accent=fg;
            return 1;
        }
    }
    return 0;
}

unsigned theme_plugin_color(const char *hex) {
    if(!hex || strlen(hex)!=7) return 0;
    char text[10];
    snprintf(text,sizeof(text),"\"%s\"",hex);
    const char *p=text;
    unsigned accent;
    ew_theme_t t;
    return color(&p,&accent) && layer(accent,&t) ? accent:0;
}

int plugin_theme_active(void) { return plugin_color!=0; }

int theme_plugin_set(unsigned accent) {
    if(accent==plugin_color) return 1;
    ew_theme_t t;
    if((accent && (accent>>24)!=255) || !layer(accent,&t)) return 0;
    plugin_color=accent;
    /* Keep any P16 preview on screen. Cancel resolves the latest overlay. */
    if(!active.preview) publish_theme(t);
    return 1;
}

int theme_action(unsigned op,unsigned id) {
#ifndef EW_PREFS_HOST_TEST
    if(shell_safe) return 0;
#endif
    config_t next=saved;
    ew_theme_t t;
    switch(op) {
    case DESK_THEME_PREVIEW: case DESK_THEME_APPLY:
        if(id>=EW_THEME_COUNT) return 0;
        next.id=id;
        break;
    case DESK_THEME_CANCEL:
        if(id) return 0;
        break;
    case DESK_THEME_RELOAD:
        next=(config_t){.id=defaults.id};
        if(id || !folder(0) || load(file,&next)!=1) return 0;
        break;
    default: return 0;
    }
    if(!resolve(&next,&t)) return 0;
    if(op==DESK_THEME_APPLY && !persist(&next)) return 0;
    if(op==DESK_THEME_RELOAD) {
        int n=format(&next);
        if(n) store(backup,n);
    }
    t.preview=op==DESK_THEME_PREVIEW;
    if(!t.preview) saved=next;
    if(op==DESK_THEME_CANCEL && plugin_color && !layer(plugin_color,&t)) return 0;
    if(op==DESK_THEME_RELOAD || op==DESK_THEME_APPLY) plugin_color=0;
    return publish_theme(t);
}
