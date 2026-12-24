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
     0xff000000,0xffffffff,0xff00ffff,0xffffff00,0xff000000,0xffffffff,12,0,0,1,2,1,0},
    /* Desktop 2.0. Preserve 0..3 so existing preferences and scripts keep their semantics. */
    {EW_FOREST,1,0xff171e1a,0xff202a24,0xffe4ede6,0xffa2b3a7,0xff9ccfa6,0xff111713,0xffa7d9ae,0xff34463b,
     0xff111713,0xffe4ede6,0xffeac58a,0xff9ccfa6,0xff171e1a,0xffe4ede6,8,8,44,1,0,0,0},
    {EW_TOKYO,1,0xff1a1b26,0xff24283b,0xffc0caf5,0xff9aa5ce,0xff7aa2f7,0xff11121a,0xff7dcfff,0xff414868,
     0xff16161e,0xffc0caf5,0xffbb9af7,0xff7aa2f7,0xff1a1b26,0xffc0caf5,8,6,40,0,1,0,0},
    {EW_MOCHA,1,0xff1e1e2e,0xff313244,0xffcdd6f4,0xffbac2de,0xffcba6f7,0xff11111b,0xff89dceb,0xff585b70,
     0xff181825,0xffcdd6f4,0xfff5e0dc,0xffcba6f7,0xff1e1e2e,0xffcdd6f4,8,8,48,1,1,0,0},
    {EW_GRUVBOX,1,0xff282828,0xff3c3836,0xffebdbb2,0xffd5c4a1,0xfffabd2f,0xff1d2021,0xffb8bb26,0xff665c54,
     0xff1d2021,0xffebdbb2,0xfffe8019,0xfffabd2f,0xff282828,0xffebdbb2,8,4,36,0,1,0,0},
    {EW_NORD,1,0xff2e3440,0xff3b4252,0xffeceff4,0xffd8dee9,0xff88c0d0,0xff242933,0xff8fbcbb,0xff59667e,
     0xff272d38,0xffeceff4,0xffebcb8b,0xff88c0d0,0xff2e3440,0xffeceff4,8,6,40,0,1,0,0},
    /* Imported colours are copied to the user's JSON, never to the executable or argv. */
    {EW_CUSTOM,1,0,0,0,0,0,0,0,0,0,0,0,0,0,0,8,8,44,1,0,0,0}
};

struct field { const char *name; unsigned offset,min,max; };
#define TOKEN(f,a,b) {#f,offsetof(ew_theme_t,f),a,b}
#define COLOR(f) TOKEN(f,0,0)
static const struct field fields[]={
    COLOR(bg),COLOR(surface),COLOR(ink),COLOR(muted),COLOR(accent),COLOR(on_accent),
    COLOR(focus),COLOR(border),COLOR(terminal_bg),COLOR(terminal_fg),COLOR(cursor),
    COLOR(selection),COLOR(editor_bg),COLOR(editor_fg),
    TOKEN(gap,4,16),TOKEN(radius,0,18),TOKEN(shadow,0,255),
    TOKEN(icons,0,1),TOKEN(wallpaper,0,2),TOKEN(font,0,1),
    /* A stored preference, deliberately outside the P16 palette ABI. */
    {"reduced",sizeof(ew_theme_t),0,1}
};
enum { COUNT=sizeof(fields)/sizeof(fields[0]), REDUCED=COUNT-1, COLOR_COUNT=14, LIMIT=1024 };
typedef struct { unsigned id,mask,value[COUNT]; } config_t;
static config_t defaults,saved;
static ew_theme_t active;
static unsigned revision,plugin_color;
static int reduced;
int theme_reduced(void) { return reduced; }
static int motion_pref(void) {
    return (saved.mask&(1u<<REDUCED) ? &saved:&defaults)->value[REDUCED];
}
static char data[LIMIT+1],check[LIMIT+1],dir[128];
static const char *file="theme.json",*backup="theme.last.json";

#include "theme-ink.h"

static int resolve(const config_t *cfg,ew_theme_t *t) {
    if(cfg->id>=EW_THEME_COUNT) return 0;
    *t=palettes[cfg->id];
    for(unsigned i=0;i<REDUCED;i++) {
        const config_t *source=cfg->mask&(1u<<i) ? cfg:&defaults;
        if(source->mask&(1u<<i))
            memcpy((char*)t+fields[i].offset,&source->value[i],sizeof(unsigned));
    }
    if(cfg->id==EW_CUSTOM) {
        if((cfg->mask&((1u<<COLOR_COUNT)-1))!=((1u<<COLOR_COUNT)-1)) return 0;
        t->dark=ew_luminance(t->bg)<ew_luminance(t->ink);
    }
    return ew_contrast(t->ink,t->bg,45) && ew_contrast(t->ink,t->surface,45) &&
           ew_contrast(t->muted,t->bg,45) && ew_contrast(t->muted,t->surface,45) &&
           ew_contrast(t->focus,t->bg,30) && ew_contrast(t->on_accent,t->accent,45) &&
           ew_contrast(ew_selection_ink(t),t->selection,45) && ew_contrast(t->selection,t->bg,30) &&
           ew_contrast(t->selection,t->editor_bg,30) && ew_contrast(t->focus,t->editor_bg,30) &&
           ew_contrast(t->accent,t->bg,30) &&
           ew_contrast(t->terminal_fg,t->terminal_bg,45) && ew_contrast(t->cursor,t->terminal_bg,30) &&
           ew_contrast(t->editor_fg,t->editor_bg,45);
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

/* One flat colours table. Reject duplicate keys, sections, inline commands,
 * overlong files and non-colour data. ANSI palette entries are validated
 * but not executed or passed through to arbitrary terminal configuration. */
static const char *horizontal(const char *p) {
    while(*p==' ' || *p=='\t') ++p;
    return p;
}

static unsigned blend(unsigned a,unsigned b,unsigned weight) {
    unsigned out=0xff000000;
    for(int i=0;i<24;i+=8)
        out|=((((a>>i)&255)*(100-weight)+((b>>i)&255)*weight)/100)<<i;
    return out;
}

static int import_colors(config_t *cfg) {
    static const char *const keys[]={
        "background","foreground","accent","cursor","selection_background","selection_foreground",
        "color0","color1","color2","color3","color4","color5","color6","color7",
        "color8","color9","color10","color11","color12","color13","color14","color15"
    };
    enum { KEYS=sizeof(keys)/sizeof(*keys) };
    unsigned seen=0,v[KEYS]={0};
    char path[160];
    if(!folder(0)) return 0;
    snprintf(path,sizeof(path),"%s/colors.toml",dir);
    if(read_config(path,data,getuid())<=0) return 0;
    const char *p=space(data);
    while(*p) {
        if(*p!='#') {
            const char *key=p;
            while((*p>='a'&&*p<='z')||(*p>='0'&&*p<='9')||*p=='_') ++p;
            size_t len=p-key;
            unsigned i=0;
            while(i<KEYS && (strlen(keys[i])!=len || strncmp(keys[i],key,len))) ++i;
            if(i==KEYS || (seen&(1u<<i))) return 0;
            seen|=1u<<i;
            p=horizontal(p);
            if(*p!='=') return 0;
            p=horizontal(p+1);
            if(!color(&p,&v[i])) return 0;
            p=horizontal(p);
            if(*p && *p!='#' && *p!='\r' && *p!='\n') return 0;
        }
        if(*p=='#') while(*p && *p!='\n') ++p;
        p=space(p);
    }
    if((seen&7)!=7) return 0;
    unsigned bg=v[0],ink=v[1],accent=v[2];
    unsigned on=ew_auto_ink(accent);
    if(v[5] && !ew_contrast(v[5],v[4]?v[4]:accent,45)) return 0;
    unsigned surface=blend(bg,ink,6),muted=blend(bg,ink,74);
    if(!ew_contrast(ink,surface,45)) surface=bg;
    if(!ew_contrast(muted,surface,45) || !ew_contrast(muted,bg,45)) muted=ink;
    *cfg=(config_t){.id=EW_CUSTOM,.mask=(1u<<COLOR_COUNT)-1,
        .value={bg,surface,ink,muted,accent,on,accent,blend(bg,ink,20),
                bg,ink,v[3]?v[3]:accent,v[4]?v[4]:accent,bg,ink}};
    return 1;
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
unsigned theme_saved_dark(void) { ew_theme_t t; return resolve(&saved,&t) && t.dark; }

void theme_init(int dark) {
    defaults=(config_t){.id=dark<0 ? EW_FOREST:dark ? EW_DARK:EW_DEFAULT};
    load("/usr/share/ewdesktop/defaults/theme.json",&defaults);
    saved=(config_t){.id=defaults.id};
    int status=0;
    if(folder(0)) {
        status=load(file,&saved);
        if(status<=0) load(backup,&saved);
    }
    resolve(&saved,&active);
    plugin_color=0;
    reduced=motion_pref();
    revision=1;
    klog("P16_INIT theme=%s config=%d\n",theme_names[active.id],status);
}

static int publish_theme(ew_theme_t t) {
    int next=motion_pref();
    if(reduced==next && !memcmp(&t,&active,sizeof(t))) return 1;
    reduced=next;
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
    unsigned fg=ew_contrast(0xffffffff,accent,45) ? 0xffffffff:0xff000000;
    for(int i=0;i<3;i++) {
        if(i) {
            /* A high contrast plugin may replace the base palette. Keep
             * explicit style overrides even on that alternate palette. */
            unsigned wallpaper=t->wallpaper,icons=t->icons,font=t->font;
            *t=palettes[i==1 ? EW_DEFAULT:EW_DARK];
            t->wallpaper=wallpaper; t->icons=icons; t->font=font;
        }
        if(ew_contrast(accent,t->bg,30) && ew_contrast(accent,t->editor_bg,30) &&
           ew_contrast(fg,accent,45)) {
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

/* A palette reset must not turn off an accessibility preference. */
int theme_set_reduced(unsigned value) {
#ifndef EW_PREFS_HOST_TEST
    if(shell_safe) return 0;
#endif
    if(value>1 || active.preview) return 0;
    if((unsigned)reduced==value) return 1;
    config_t next=saved;
    next.mask|=1u<<REDUCED;
    next.value[REDUCED]=value;
    if(!persist(&next)) return 0;
    saved=next;
    return publish_theme(active);
}

/* Only the three named fields are mutable through Settings. Preview
 * colours must never leak into the saved document. */
int theme_customize(unsigned field,unsigned value) {
#ifndef EW_PREFS_HOST_TEST
    if(shell_safe) return 0;
#endif
    if(active.preview || field<EW_CUSTOM_WALLPAPER || field>EW_CUSTOM_RESET ||
       (field==EW_CUSTOM_RESET && value)) return 0;
    const unsigned offsets[]={offsetof(ew_theme_t,wallpaper),
        offsetof(ew_theme_t,icons),offsetof(ew_theme_t,font)};
    config_t next=saved;
    for(unsigned which=1;which<=3;which++) {
        if(field!=EW_CUSTOM_RESET && which!=field) continue;
        unsigned i=COLOR_COUNT;
        while(i<COUNT && fields[i].offset!=offsets[which-1]) i++;
        if(i==COUNT || value>fields[i].max) return 0;
        if(field==EW_CUSTOM_RESET) {
            next.mask&=~(1u<<i);
            next.value[i]=0;
        } else {
            next.mask|=1u<<i;
            next.value[i]=value;
        }
    }
    ew_theme_t t;
    if(!resolve(&next,&t)) return 0;
    if(!memcmp(&next,&saved,sizeof(saved))) return 1;
    if(!persist(&next)) return 0;
    saved=next;
    if(plugin_color) layer(plugin_color,&t);
    klog("P25_STYLE field=%u value=%u\n",field,value);
    return publish_theme(t);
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
        if(id==EW_CUSTOM) {
            if(!import_colors(&next)) return 0;
            for(unsigned i=COLOR_COUNT;i<COUNT;i++) if(saved.mask&(1u<<i)) {
                next.mask|=1u<<i;
                next.value[i]=saved.value[i];
            }
        } else {
            if(next.id==EW_CUSTOM) next.mask&=~((1u<<COLOR_COUNT)-1);
            next.id=id;
        }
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
