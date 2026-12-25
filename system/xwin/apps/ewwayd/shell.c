#include "wm.h"
#include "resident.h"
#include "plugins.h"
#include "plugin-assets.h"
#include "native.h"
#include "shell.h"
#include "services.h"
#include "lock.h"
#include "panel.h"
#include "chrome.h"
#include "theme-ink.h"
#include "prefs.h"
#ifndef EWWAYD_LEGACY
#include "session-query.h"
#endif
#include <ewoksys/kernel_tic.h>
#include <sys/random.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include "typography.h"
#include <graph/graph_png.h>
#include <stdio.h>
#include <stdlib.h>

#if defined(EWWAYD_GK_NATIVE) && !defined(EWWAYD_GK_SYSTEM)
#define GK_USER_TRIAL
int shell_p4_path;
#define P4 "/home/misa/wlp4/"
#define NSH P4 "wlnsh"
#define PALETTE P4 "palette"
#else
#define NSH "/apps/nsh/wlnsh"
#define PALETTE "/apps/palette/palette"
#endif
#define DAILY "/apps/daily/daily"
#define ONLINE "/apps/online/online"
#define THEME "/usr/x/themes/misawm/"
#define APP_ROW(key,title,en,zh,badge,color,icon,cmd,res,slot,multi,w,h) {title,zh,icon,cmd,res,slot,multi},
static struct {
    const char *title,*zh,*icon,*command,*resource;
    int slot,multi;
} apps[]={ EW_APPS(APP_ROW) };
#undef APP_ROW
#define APP_NAME(key,...) EW_APP_ID(key),
static const char *const ids[]={ EW_APPS(APP_NAME) };
#undef APP_NAME
enum { FIRST_DAILY=EW_APP_files-1, SETTINGS_APP=EW_APP_settings-1, FIRST_ONLINE=EW_APP_network-1,
       DESKTOP_APP=EW_APP_desktop-1, APP_COUNT=EW_APP_COUNT };
static int rows[APP_COUNT],row_count;
static int pinned[APP_COUNT];
static int dock[APP_COUNT],half_width,dock_page,dock_pages;
static int menu_page;
enum { MENU_ROWS=7, MENU_FOOT=92+MENU_ROWS*54 };

static int page_for(int app) {
    return app<FIRST_DAILY ? 0:app<FIRST_ONLINE ? 1:2;
}

static int page_app(int page,int row) {
    for(int i=0;i<row_count;i++)
        if((rows[i]!=DESKTOP_APP || !resident_requested()) &&
           page_for(rows[i])==page && !row--) return rows[i];
    return -1;
}

static int next_page(int direction) {
    int p=menu_page;
    do p=(p+direction+3)%3; while(page_app(p,0)<0);
    return p;
}
static int recent[DESK_RECENTS],recent_count;
static void remember(int app) {
    if(app==DESKTOP_APP) return;
    int pos=0;
    while(pos<recent_count && recent[pos]!=app) pos++;
    if(pos==recent_count && recent_count<DESK_RECENTS) recent_count++;
    if(pos>=DESK_RECENTS) pos=DESK_RECENTS-1;
    for(;pos;pos--) recent[pos]=recent[pos-1];
    recent[0]=app;
}
typedef struct {
    int pid,cancel,slow;
    unsigned uuid,id,token;
    uint64_t began;
} launch_t;
static launch_t pending[APP_COUNT];
static unsigned last_mapped[APP_COUNT];
static const char *nsh_path=NSH;
static char p11_cmd[APP_COUNT][96];
static const char foot_cmd[]="/bin/foot";
static const char *fallback[APP_COUNT];
static int desktop_available;
static struct {
    unsigned mapped_id,closing_id,attempts;
    uint64_t retry_at,first_failure;
    int recovering;
} desktop;
static graph_t *wall,*icons[APP_COUNT],*logo;
static font_t *font,*medium,*chinese,*regular_cn;
static int menu,pressed,ime,offset,soft,shift;
static int resident_chinese,open_fonts,held_key;
static uint64_t key_until;
static void policy_tick(uint64_t now);
static char composition[25];
static const char *choices="";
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
    if(text_enabled(focus)) text_preedit(focus,composition);
    redraw=1;
}

static graph_t *icon(const char *path,int size) {
    graph_t *src=png_image_new(path);
    if(!src) return NULL;
    graph_t *dst=graph_scale_fitf(src,size,size);
    if(src!=dst) graph_free(src);
    return dst;
}

/* Resolve static artwork on first use. Missing files are negative-cached
 * so they do not turn every dock or launcher frame into VFS work. */
static graph_t *app_icon(unsigned i) {
    static unsigned char attempted[APP_COUNT];
    if(i>=APP_COUNT) return NULL;
    if(!attempted[i]) {
        attempted[i]=1;
        char path[96];
        if(apps[i].resource) {
            const char *file=strrchr(apps[i].resource,'/');
            snprintf(path,sizeof(path),"%.*s/icon.png",(int)(file-apps[i].resource),apps[i].resource);
            icons[i]=icon(path,dp(dpi_active() ? 48:44));
        }
        if(!icons[i]) {
            snprintf(path,sizeof(path),THEME "%s/icon.png",apps[i].icon);
            icons[i]=icon(path,dp(dpi_active() ? 48:44));
        }
    }
    return icons[i];
}

static void save_preferences(void) {
    if(!native_mode || shell_safe) return;
    unsigned value=theme_saved_dark()<<16;
    for(int i=0;i<DESKTOP_APP;i++) value|=pinned[i]<<i;
    if(services_save(value)) services_notify("Desktop","Preferences not saved");
}

void shell_set_dark(int enabled) {
    if(lock_active() || panel_dark()==!!enabled) return;
    if(theme_action(DESK_THEME_APPLY,enabled ? EW_DARK:EW_DEFAULT))
        save_preferences();
    else services_notify("Desktop","Theme could not be saved");
}

static int shell_blocked(void) {
#ifndef EWWAYD_LEGACY
    if(native_mode && native_sleeping()) return 1;
#endif
    return lock_active();
}

/* Return only observed service values. The application may poll while
 * waiting for the worker to confirm an adjustment. Never retarget a late
 * request to another window or accept settings commands during lock. */
int shell_settings(peer_t *p,unsigned op,const word *a,unsigned n) {
    if((op!=4 || n) && (op!=5 || n!=2 || a[0]>2 || a[1]>(a[0] ? 100u:1u))) return -1;
    if(!native_mode || shell_blocked() || !focus || focus->conn->owner!=p->conn ||
       !focus->conn->pixels || (focus->conn->app!=SETTINGS_APP+1 &&
       !shell_panel_authorized(p))) return 0;
    const service_state_t *s=services_get();
    if(op==5) {
        if(!a[0]) shell_set_dark(a[1]);
        else if(a[0]==1 && s->volume>=0) services_set_volume(a[1]);
        else if(a[0]==2 && s->brightness_control) services_set_brightness(a[1]<3 ? 3:a[1]);
    }
    return queue(p,p->id[EW_TEXT],5,(word[]){panel_dark(),s->volume,s->brightness,s->brightness_control},4);
}

/* Only fixed executable and resource paths enter commands. The desktop
 * stays native unless the dedicated user trial or image opted in. */
#ifdef GK_USER_TRIAL
static int nsh_trial(int group) {
    return group==GK_NSH_TRIAL || group==GK_DPI_TRIAL || group==GK_P13_TRIAL;
}
#endif
static int p11_enabled(void) {
#ifdef GK_USER_TRIAL
    return nsh_trial(shell_p4_path);
#else
    char buf[3];
    int fd=open("/etc/wayland-p11",O_RDONLY|O_NONBLOCK);
    if(fd<0) return 0;
    int ok=read(fd,buf,sizeof(buf))==2 && !memcmp(buf,"1\n",2);
    close(fd);
    return ok;
#endif
}

static int installed(const char *path) {
    fsinfo_t st;
    return path && !vfs_get_by_name(path,&st) && st.type==FS_TYPE_FILE && st.stat.size;
}
#ifdef GK_USER_TRIAL
#define NSH_FILE(file) (shell_p4_path==GK_P13_TRIAL ? GK_P13_DIR file:shell_p4_path==GK_DPI_TRIAL ? GK_DPI_DIR file:GK_NSH_DIR file)
#define P11_FILE(file) NSH_FILE("res/p11/" file)
#else
#define P11_FILE(file) "/apps/nsh/res/p11/" file
#endif

static int p11_resources(int app) {
    char path[96];
    snprintf(path,sizeof(path),P11_FILE("%s.tsx"),strrchr(ids[app],'.')+1);
    return installed(nsh_path) && installed(P11_FILE("ui.tsx")) && installed(path) &&
           ((app!=FIRST_DAILY && app!=11) || installed(P11_FILE("documents.tsx")));
}

static int clock_only;
static void preferences_init(void);
#include "modes.inc"
#include "recovery.inc"
static void spaces_init(void);
static void load_wallpaper(void);
void shell_init(void) {
    const char *lang=getenv("NSH_LANG");
    if(!lang) lang=getenv("LANG");
    resident_chinese=lang && !strncmp(lang,"zh",2);
    if(!shell_enabled()) return;
    shell_safe=native_mode && recovery_safe();
    if(!shell_safe) profile_init();
    spaces_init();
    if(p17_enabled()) {
        p17_shortcuts_init();
        preferences_init();
        klog("P23_CHROME bar=%d title=%d gap=%d\n",bar_height(),title_height(),tile_gap());
    }
    if(p17_enabled()) resume_load();
    int prefs=!native_mode || shell_safe ? -1:p17_enabled() ? migrate_preferences():prefs_load();
    for(int i=0;i<DESKTOP_APP;i++) pinned[i]=prefs<0 ? apps[i].slot!=0:(prefs>>i)&1;
    if(p17_enabled() && prefs<0) pinned[EW_APP_terminal-1]=1;
    if(prefs>=0) {
        panel_theme(prefs&(1<<16));
        klog("SHELL_PREFS_LOADED\n");
    }
    if(!shell_safe) theme_init(prefs<0 && p17_enabled() ? -1:panel_dark());
    panel_theme(theme_current()->dark);
    font=font_new("Roboto-Regular",true);
    medium=font_new("Roboto-Medium",true);
    regular_cn=wl_body_cn();
    chinese=font_new("system-cn",false);
    klog("WL_FONTS body=%s title=%s han=%s han_title=%s\n",
         font ? font->name:"-",medium ? medium->name:"-",
         regular_cn ? regular_cn->name:"-",chinese ? chinese->name:"-");
    logo=icon("/usr/system/icons/ewok.png",dp(26));
    fsinfo_t st;
    int external=native_mode && !shell_safe;
#ifdef GK_USER_TRIAL
    external=external && shell_p4_path;
#endif
    const char *exe="/apps/ewwayd/ewwayd",*daily=DAILY,*online=ONLINE;
#ifdef GK_USER_TRIAL
    exe=shell_p4_path ? P4 "ewwayd":"/home/misa/wlnative/ewwayd";
    daily=online=NULL;
    int group=shell_p4_path;
    if(group==GK_FONT_TRIAL || nsh_trial(group)) {
        /* Allow an incremental typography trial without replacing any P9 binary. */
        exe=nsh_trial(group) ? NSH_FILE("ewwayd"):GK_FONT_DIR "ewwayd";
#define STAGED(file) (!vfs_get_by_name(GK_FONT_DIR file,&st) && st.type==FS_TYPE_FILE && st.stat.size)
        daily=STAGED("daily") ? GK_FONT_DIR "daily":"/home/misa/wlp9/daily";
        online=STAGED("online") ? GK_FONT_DIR "online":"/home/misa/wlp9/online";
        int local_nsh=STAGED("wlnsh");
#undef STAGED
#define TRIAL_NSH(args) (local_nsh ? GK_FONT_DIR "wlnsh" args:"/home/misa/wlp9/wlnsh" args)
        nsh_path=apps[2].command=TRIAL_NSH("");
        apps[3].command="/home/misa/wlp9/palette";
        apps[4].command=TRIAL_NSH(" --gallery");
        apps[5].command=TRIAL_NSH(" --gomoku");
        apps[6].command=TRIAL_NSH(" --activity");
#undef TRIAL_NSH
        if(nsh_trial(group) && installed(NSH_FILE("wlnsh"))) {
            nsh_path=apps[2].command=NSH_FILE("wlnsh");
            apps[4].command=NSH_FILE("wlnsh --gallery");
            apps[5].command=NSH_FILE("wlnsh --gomoku");
            apps[6].command=NSH_FILE("wlnsh --activity");
        }
        klog("WL_FONT_APPS daily=%s online=%s nsh=%s\n",daily,online,nsh_path);
    }
    if(group==10) {
        /* Keep app binaries together. Built-ins always use this compositor. */
        static const char *const names[]={"wlnsh","palette","daily","online"};
        int complete[2]={1,1};
        for(int v=9;v<=10;v++) for(unsigned i=0;i<sizeof(names)/sizeof(*names);i++) {
            char path[96];
            snprintf(path,sizeof(path),"/home/misa/wlp%d/%s",v,names[i]);
            if(vfs_get_by_name(path,&st) || st.type!=FS_TYPE_FILE || !st.stat.size) complete[v-9]=0;
        }
        if(!complete[1] && complete[0]) group=9;
        klog("WL_P10_APP_GROUP version=%d\n",group);
    }
    if(group>=5 && group<=10) {
#define GK_COMMAND(cmd) (group==10 ? "/home/misa/wlp10/" cmd : \
                         group==9 ? "/home/misa/wlp9/" cmd : \
                         group==8 ? "/home/misa/wlp8/" cmd : \
                         group==7 ? "/home/misa/wlp7/" cmd : \
                         group==6 ? "/home/misa/wlp6/" cmd : "/home/misa/wlp5/" cmd)
        if(group>=9) {
            daily=GK_COMMAND("daily");
            online=GK_COMMAND("online");
        }
        exe=shell_p4_path==10 ? "/home/misa/wlp10/ewwayd":GK_COMMAND("ewwayd");
        nsh_path=apps[2].command=GK_COMMAND("wlnsh");
        apps[3].command=GK_COMMAND("palette");
        apps[4].command=GK_COMMAND("wlnsh --gallery");
        apps[5].command=GK_COMMAND("wlnsh --gomoku");
        apps[6].command=GK_COMMAND("wlnsh --activity");
#undef GK_COMMAND
    }
#elif defined(EWWAYD_LEGACY)
    if(gk_mode) exe="/home/misa/wlp3e890/ewwayd";
#endif
    static char builtins[2][96];
    for(int i=0;i<2;i++) {
        snprintf(builtins[i],sizeof(builtins[i]),"%s app %s",exe,i ? "calc":"notes");
        apps[i].command=builtins[i];
    }
    static char commands[APP_COUNT-FIRST_DAILY][96];
    int have_daily=external && daily && !vfs_get_by_name(daily,&st);
    int have_online=external && online && !vfs_get_by_name(online,&st);
    for(int i=FIRST_DAILY;i<DESKTOP_APP;i++) {
        const char *path=i<FIRST_ONLINE ? daily:online;
        if(!path) continue;
        char *cmd=commands[i-FIRST_DAILY];
        snprintf(cmd,96,"%s %s",path,strrchr(ids[i],'.')+1);
        apps[i].command=cmd;
    }
    int nsh=external && !vfs_get_by_name(nsh_path,&st);
    int palette=external && !vfs_get_by_name(apps[3].command,&st);
    int trial=external && p11_enabled() && nsh;
#ifdef GK_USER_TRIAL
    trial=trial && !strcmp(nsh_path,NSH_FILE("wlnsh"));
#endif
    for(int i=0;i<APP_COUNT;i++) {
        if(i==DESKTOP_APP && trial && prefs_native_shell()) {
            klog("P13_PANEL native-only\n");
            continue;
        }
        int native=i<2 || (i==3 && palette) ||
            (i>=FIRST_DAILY && i<DESKTOP_APP && (i<FIRST_ONLINE ? have_daily:have_online));
        if(apps[i].resource) {
            if(!nsh || vfs_get_by_name(apps[i].resource,&st)) continue;
        } else if(trial && p11_resources(i)) {
            if(native) fallback[i]=apps[i].command;
            snprintf(p11_cmd[i],sizeof(p11_cmd[i]),"%s --p11 %s",nsh_path,strrchr(ids[i],'.')+1);
            apps[i].command=p11_cmd[i];
#ifndef GK_USER_TRIAL
            /* Keep the terminal wire ID, launch tokens, hotkeys, pins and
             * explicit-new-window policy. An older root can still use NSH. */
            if(i==EW_APP_terminal-1 && installed(foot_cmd)) {
                apps[i].command=foot_cmd;
                klog("FOOT_DEFAULT %s\n",foot_cmd);
            }
#endif
            if(i==DESKTOP_APP) desktop_available=1;
            klog("P11_ENTRY %d %s\n",i,ids[i]);
        } else if(!native) continue;
        rows[row_count++]=i;
    }
    if(!shell_safe) load_wallpaper();
    redraw=1;
    klog("SHELL_READY %dx%d\n",desktop_w,desktop_h);
}

static unsigned wall_id=~0u;
static void load_wallpaper(void) {
    unsigned id=theme_current()->wallpaper;
    if(wall_id==id) return;
    wall_id=id;
    if(wall) { graph_free(wall); wall=NULL; }
    if(id==2) return;
    graph_t *src=id==1 ? png_image_new("/usr/x/themes/misawm/xwm/dawn.png"):NULL;
#ifdef GK_USER_TRIAL
    if(!src && (shell_p4_path==10 || shell_p4_path==GK_FONT_TRIAL || nsh_trial(shell_p4_path))) src=png_image_new("/home/misa/wlp10/ewok-endor.png");
    if(!src && (shell_p4_path==9 || shell_p4_path==10 || shell_p4_path==GK_FONT_TRIAL || nsh_trial(shell_p4_path))) {
        src=png_image_new("/home/misa/wlp9/ewok-endor.png");
        if(!src) src=png_image_new("/home/misa/wlp8/ewok-endor.png");
    }
    if(!src && shell_p4_path==8) src=png_image_new("/home/misa/wlp8/ewok-endor.png");
    if(!src && shell_p4_path==7) src=png_image_new("/home/misa/wlp7/ewok-endor.png");
#endif
    if(!src) src=png_image_new("/usr/system/images/wallpapers/ewok-endor.png");
    if(!src) src=png_image_new("/usr/x/themes/misawm/xwm/dawn.png");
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
}

void shell_theme_refresh(void) {
    if(!shell_safe) load_wallpaper();
    redraw=1;
}

void shell_finish(void) {
    resident_finish();
    if(wall) graph_free(wall);
    if(logo) graph_free(logo);
    for(int i=0;i<APP_COUNT;i++) if(icons[i]) graph_free(icons[i]);
    if(medium) font_free(medium);
    if(regular_cn) font_free(regular_cn);
    if(chinese) font_free(chinese);
    if(font) font_free(font);
}

static unsigned window_app(const connection_t *c) {
    return c->app ? c->app:c->owner->app;
}

/* Translate the default caption only on identified application surfaces.
 * A child panel, document name or unregistered client's title is its own.
 * Leave the Wayland title, wire ID and session identity untouched. */
const char *shell_window_title(const connection_t *c) {
    if(!*c->title) return "Wayland";
    unsigned id=c->app;
    if(resident_chinese && id && id<=APP_COUNT &&
       (!strcmp(c->title,apps[id-1].title) ||
        (id==EW_APP_editor && !strcmp(c->title,"Text Editor"))))
        return apps[id-1].zh;
    return c->title;
}

/* The stacking order follows the last activation, including workspaces
 * and minimized windows. Prefer a root window over its child surfaces. */
static peer_t *find_app(int i) {
    peer_t *child=NULL;
    for(int j=wm_count-1;j>=0;j--) {
        peer_t *p=wm_stack[j];
        if(!p->conn->pixels || window_app(p->conn)!=(unsigned)i+1) continue;
        if(p->conn->app) return p;
        if(!child) child=p;
    }
    return child;
}

static int dock_extra(int j) { return (175+70*(j/2))*(j%2 ? 1:-1); }

/* Keep the original four anchors stable as applications open and close.
 * Unpinned running applications remain reachable until the last window exits. */
static int dock_slots(int slots[APP_COUNT],int extra[APP_COUNT]) {
    int count=0;
    memset(slots,0,sizeof(int)*APP_COUNT);
    for(int r=0;r<row_count;r++) {
        int i=rows[r];
        if(!pinned[i] && !find_app(i)) continue;
        if(!apps[i].slot) extra[count++]=i;
        else slots[i]=apps[i].slot;
    }
    return count;
}

void shell_snapshot(desktop_state_t *out) {
    *out=(desktop_state_t){.workspace=wm_space,.dark=!!panel_dark(),.dpi=EW_DPI_STATE};
    if(focus) out->focused=window_app(focus->conn);
    for(int r=0;r<row_count;r++) {
        int i=rows[r];
        out->available|=1u<<i;
        if(pinned[i]) out->pinned|=1u<<i;
        if(pending[i].pid && !pending[i].cancel) out->starting|=1u<<i;
    }
    for(int j=0;j<wm_count;j++) {
        connection_t *c=wm_stack[j]->conn;
        unsigned id=window_app(c);
        if(c->pixels && id && id<=APP_COUNT) {
            out->running|=1u<<(id-1);
            out->windows[id-1]++;
        }
    }
    for(int j=0;j<recent_count;j++) out->recent[j]=recent[j]+1;
    /* Publish the full left-to-right Dock before pagination without
     * moving the native Dock page or losing an off-screen application. */
    int slots[APP_COUNT],extra[APP_COUNT];
    int count=dock_slots(slots,extra);
    for(int j=0;j<count;j++) slots[extra[j]]=dock_extra(j);
    int used=0;
    for(int i=0;i<APP_COUNT;i++) if(slots[i]) {
        int j=used++;
        while(j && slots[out->dock[j-1]-1]>slots[i]) {
            out->dock[j]=out->dock[j-1];
            j--;
        }
        out->dock[j]=i+1;
    }
}

static void dock_layout(void) {
    int extra[APP_COUNT],count=dock_slots(dock,extra);
    half_width=0;
    int capacity=(ui_width()-340)/140*2;
    if(capacity<2) capacity=2;
    if(count>capacity && capacity>2) capacity-=2; /* Reserve arrow targets. */
    dock_pages=count ? (count+capacity-1)/capacity:1;
    if(dock_page>=dock_pages) dock_page=dock_pages-1;
    for(int j=0;j<capacity && j+dock_page*capacity<count;j++) {
        int i=extra[j+dock_page*capacity];
        dock[i]=dock_extra(j);
    }
    if(dock_pages>1) half_width=150+35*capacity+50;
    else for(int i=0;i<APP_COUNT;i++) if(dock[i]) {
        int edge=(dock[i]<0 ? -dock[i]:dock[i])+45;
        if(edge>half_width) half_width=edge;
    }
}

static int matches(int i,const char *cmd) {
    const char *expected=apps[i].command;
    if(!expected) return 0;
    size_t len=strlen(expected);
    if(!strncmp(cmd,expected,len) && !cmd[len+strspn(cmd+len," ")]) return 1;
    /* Allow direct use of the original terminal after a Foot install and
     * reconnection of already running clients. Never substitute another
     * executable while a compositor-issued launch token is outstanding. */
#ifndef GK_USER_TRIAL
    if(i==EW_APP_terminal-1 && p11_cmd[i][0] && !pending[i].token) {
        if(!strcmp(cmd,p11_cmd[i]) || (fallback[i] && !strcmp(cmd,fallback[i]))) return 1;
        if(!strcmp(cmd,foot_cmd)) return 1;
    }
#endif
    if(expected==p11_cmd[i] || expected==foot_cmd) return 0;
    if(i>=FIRST_DAILY && !strncmp(cmd,expected,len) && cmd[len]==' ') {
        const char *arg=cmd+len+strspn(cmd+len," ");
        return *arg!=0; /* An optional initial path belongs to the same app. */
    }
    if(!apps[i].resource) return 0;
    size_t base=strlen(nsh_path);
    if(strncmp(cmd,nsh_path,base) || cmd[base]!=' ') return 0;
    cmd+=base+strspn(cmd+base," ");
    len=strlen(apps[i].resource);
    return !strncmp(cmd,apps[i].resource,len) && !cmd[len+strspn(cmd+len," ")];
}

static int live(const procinfo_t *p) {
    return p->type==TASK_TYPE_PROC && p->state!=ZOMBIE && p->state!=UNUSED &&
        p->uid==(int)getuid() && p->gid==(int)getgid() && p->uuid;
}

static int existing(int i,procinfo_t *result) {
    int cap=syscall0(SYS_GET_PROCS_NUM);
    if(cap<=0 || cap>16384) return -1;
    cap+=32;
    procinfo_t *ps=malloc(cap*sizeof(*ps));
    if(!ps) return -1;
    int count=syscall2(SYS_GET_PROCS,cap,(ewokos_addr_t)ps);
    int found=count<0 || count>=cap ? -1:0;
    for(int j=0;j<count && j<cap;j++) {
        procinfo_t *p=&ps[j];
        if(p->uuid==last_mapped[i] || !live(p) || !matches(i,p->cmd)) continue;
        *result=*p;
        found=1;
        break;
    }
    free(ps);
    return found;
}

static void trace_start(int i,const char *stage) {
#ifdef EW_P5_TRACE
    launch_t *s=&pending[i];
    uint64_t now=kernel_tic_ms(0);
    klog("P5_START id=%u app=%s stage=%s t_ms=%llu elapsed_ms=%llu\n",
         s->id,ids[i],stage,(unsigned long long)now,(unsigned long long)(now-s->began));
#else
    (void)i;
    (void)stage;
#endif
}

static int number(const char **s,word *value,char sep) {
    const char *p=*s;
    uint64_t v=0;
    while(*p>='0' && *p<='9') {
        v=v*10+(*p++-'0');
        if(v>UINT32_MAX) return -1;
    }
    if(p==*s || *p!=sep) return -1;
    *value=v;
    *s=p+1;
    return 0;
}

/* This ABI lacks peer credentials. The process snapshot and one-use launch
 * token correlate windows; they do not authorize privileged operations. */
static int identify_peer(connection_t *c,word pid,word uuid,procinfo_t *info) {
#ifdef SO_PEERCRED
    struct ucred peer;
    uint32_t size=sizeof(peer);
    if(getsockopt(c->fd,SOL_SOCKET,SO_PEERCRED,&peer,&size) || size!=sizeof(peer) ||
       peer.pid!=pid || peer.uid!=getuid() || peer.gid!=getgid()) return -1;
#else
    (void)c;
#endif
    return pid>1 && pid<=INT32_MAX && !proc_info(pid,info) && live(info) &&
           info->uuid==uuid ? 0:-1;
}

int shell_identify(peer_t *p,const char *id) {
    connection_t *c=p->conn;
    const char *suffix=strchr(id,'@');
    if(!suffix) return 0;
    int i;
    for(i=0;i<APP_COUNT;i++)
        if(strlen(ids[i])==(size_t)(suffix-id) && !strncmp(ids[i],id,suffix-id)) break;
    if(i==APP_COUNT) return 0;
    const char *s=suffix+1;
    word token,pid,uuid;
    procinfo_t info;
    if(c->app || c->pixels || number(&s,&token,':') || number(&s,&pid,':') ||
       number(&s,&uuid,0) || identify_peer(c,pid,uuid,&info) || !matches(i,info.cmd)) return -1;
    launch_t *l=&pending[i];
    /* A Desktop role is never granted to an external process or by
     * public app ID alone. Reject replay after the first identification. */
    if(i==DESKTOP_APP && (!desktop_available || !token || !l->pid)) return -1;
    if(token && (token!=l->token || pid!=(word)l->pid || l->cancel)) return -1;
    if(l->pid && (pid!=(word)l->pid || l->token!=token || l->cancel)) return -1;
    c->settings_authorized=i==SETTINGS_APP && token && l->pid;
    if(token) l->token=0;
    c->app=i+1;
    c->app_pid=pid;
    c->app_uuid=uuid;
    if(l->pid) {
        c->start_id=l->id;
        l->uuid=uuid;
        trace_start(i,"identified");
    }
    return 0;
}

int shell_panel_authorized(peer_t *p) {
    if(!desktop_available || !desktop.mapped_id || !p || !p->conn) return 0;
    connection_t *owner=p->conn->owner;
    if(!owner || owner->app!=EW_APP_desktop) return 0;
    for(int j=0;j<wm_count;j++) {
        connection_t *c=wm_stack[j]->conn;
        if(c->owner==owner && c->pixels && c->app==EW_APP_desktop &&
           c->start_id==desktop.mapped_id && c->app_pid==owner->app_pid &&
           c->app_uuid==owner->app_uuid) return 1;
    }
    return 0;
}

void shell_closing(peer_t *p) {
    if(shell_panel_authorized(p)) desktop.closing_id=desktop.mapped_id;
}

static int notice=-1;
static const char *message;
static uint64_t clear_at;
static void show(int i,const char *msg,unsigned duration) {
    if(msg && duration && strcmp(msg,"Cancelled"))
        services_notify(i<0 ? "Desktop":apps[i].title,msg);
    notice=i;
    message=msg;
    clear_at=duration ? kernel_tic_ms(0)+duration:0;
    redraw=1;
}

void shell_limit(void) {
    if(shell_enabled()) show(-1,"Resource limit. Close a window.",5000);
}

/* Only supervise a requested panel. The native menu stays usable even
 * after a crash loop; an intentional close cancels supervision. */
static void panel_failed(uint64_t now) {
    desktop.recovering=0;
    if(!desktop.attempts || now-desktop.first_failure>=30000) {
        desktop.attempts=0;
        desktop.first_failure=now;
    }
    if(++desktop.attempts<=2) {
        desktop.retry_at=now+300*desktop.attempts;
        klog("P13_PANEL retry=%u\n",desktop.attempts);
        return;
    }
    desktop_available=0;
    desktop.retry_at=0;
    for(int r=0;r<row_count;r++) if(rows[r]==DESKTOP_APP) {
        memmove(rows+r,rows+r+1,(row_count-r-1)*sizeof(*rows));
        row_count--;
        break;
    }
    menu_page=0;
    show(-1,"Desktop unavailable. Using native menu",4000);
    klog("P13_PANEL native-fallback\n");
}

static void deliver_document(peer_t *p);
void shell_window(peer_t *p,int mapped) {
    static unsigned next_window;
    connection_t *c=p->conn;
    if(mapped) {
        if(next_window>=0x7fffffff) next_window=0;
        c->resident_id=++next_window;
    } else {
        c->resident_id=0;
        if(c->settings_authorized && theme_current()->preview)
            theme_action(DESK_THEME_CANCEL,0);
    }
    if(!c->app) return;
    int i=(int)c->app-1;
    if(i==DESKTOP_APP) {
        if(mapped) {
            desktop.mapped_id=c->start_id;
            if(desktop.recovering) {
                /* wm_insert focuses only visible windows. */
                if(focus || shell_blocked()) c->minimized=1;
                klog("P13_PANEL restored\n");
            }
            desktop.recovering=0;
            desktop.retry_at=0;
        } else {
            desktop.mapped_id=0;
            if(c->start_id==desktop.closing_id) {
                desktop.closing_id=desktop.attempts=0;
                klog("P13_PANEL closed\n");
            } else panel_failed(kernel_tic_ms(0));
        }
    }
    if(mapped) {
        remember(i);
        last_mapped[i]=c->app_uuid;
        if(pending[i].pid && pending[i].id==c->start_id) {
            trace_start(i,"mapped");
            pending[i]=(launch_t){0};
            if(notice==i) show(-1,NULL,0);
        }
        deliver_document(p);
        session_trace("mapped",c);
    }
    klog("SHELL_WINDOW %d %d %d %d %u %u\n",i,mapped,p->x,p->y,p->w,p->h);
}

static void cancel_start(void) {
    if(notice<0 || !pending[notice].pid) return;
    launch_t *l=&pending[notice];
    if(notice==DESKTOP_APP) desktop.recovering=0;
    l->cancel=1;
    l->token=0;
    trace_start(notice,"cancel");
    /* Never signal a PID on a non-atomic process snapshot. Revoke the
     * in-flight registration and close it if identify already ran. */
    for(unsigned j=0;j<CLIENTS;j++)
        if(clients[j].fd>=0 && clients[j].start_id==l->id)
            clients[j].peer.failed=1;
    show(notice,"Cancelling",0);
}

void shell_tick(uint64_t now) {
    /* Touch delivers down and up together after gesture recognition.
     * Paint one short pulse without delaying text input or holding focus. */
    if(held_key && !pressed && now>=key_until) { held_key=0; redraw=1; }
    profile_tick(now);
    panel_tick(now);
    policy_tick(now);
    resume_tick(now);
    /* Focus and text tokens can change during a commit. Defer restoring the
     * covered tile to the main loop, outside the input and map callbacks. */
    static peer_t *inset;
    peer_t *next_inset=soft && text_enabled(focus) && focus->conn->mode==WM_TILED ? focus:NULL;
    if(inset!=next_inset) {
        inset=next_inset;
        wm_reflow(focus);
    }
    static uint64_t next;
    if(now<next) return;
    next=now+100;
    if(clear_at && now>=clear_at) show(-1,NULL,0);
    for(int i=0;i<APP_COUNT;i++) {
        launch_t *l=&pending[i];
        if(!l->pid) {
            if(i==notice && !clear_at) show(-1,NULL,0);
            continue;
        }
        procinfo_t info;
        if(proc_info(l->pid,&info) || !live(&info) ||
           (info.uuid!=l->uuid && !matches(i,info.cmd))) {
            trace_start(i,l->cancel ? "cancelled":"failed");
            if(!l->cancel && apps[i].command==foot_cmd) {
                apps[i].command=p11_cmd[i];
                klog("FOOT_FALLBACK retry\n");
            } else if(!l->cancel && fallback[i] && apps[i].command==p11_cmd[i]) {
                /* No surface mapped. A deliberate retry uses the original
                 * application. Never relaunch after a user cancellation. */
                apps[i].command=fallback[i];
                klog("P11_FALLBACK %d retry\n",i);
            }
            if(l->cancel) services_notify(apps[i].title,"Launch cancelled");
            if(notice!=i && !l->cancel) services_notify(apps[i].title,"Startup failed. Retry");
            if(notice==i) show(i,l->cancel ? "Cancelled":"Startup failed. Retry",4000);
            if(i==DESKTOP_APP && !l->cancel) panel_failed(now);
            *l=(launch_t){0};
        } else if(!l->slow && !l->cancel && now-l->began>15000) {
            l->slow=1;
            services_notify(apps[i].title,"Still loading after 15 seconds");
            trace_start(i,"waiting");
            if(notice==i) show(i,"Still loading",0);
        }
    }
    if(desktop.retry_at && now>=desktop.retry_at && !shell_blocked()) {
        desktop.retry_at=0;
        desktop.recovering=1;
        if(!shell_action(DESK_LAUNCH,EW_APP_desktop)) panel_failed(now);
    }
    if(!message) for(int i=0;i<APP_COUNT;i++) if(pending[i].pid) {
        show(i,pending[i].cancel ? "Cancelling":pending[i].slow ? "Still loading":"Loading",0);
        break;
    }
}

/* A native session launched by bgrun may have no terminal at all.
 * After dropping compositor handles, reserve any empty standard slots
 * before NSH can open a socket there and printf into its own protocol.
 * Keep inherited terminals and file redirects intact. */
static int child_stdio(void) {
    for(int i=STDIN_FILENO;i<=STDERR_FILENO;i++) {
        if(fcntl(i,F_GETFD)>=0) continue;
        int fd=open("/dev/null",O_RDWR);
        if(fd<0) return -1;
        if(fd!=i) {
            int rc=dup2(fd,i);
            close(fd);
            if(rc<0) return -1;
        }
    }
    return 0;
}

static int activate(unsigned op,int app) {
    peer_t *p=find_app(app);
    if((op==DESK_FOCUS && !p) || (op==DESK_NEW_WINDOW && !apps[app].multi)) return 0;
    panel_close();
    static unsigned next_id;
    menu=0;
    redraw=1;
    if(p && op!=DESK_NEW_WINDOW) {
        int minimized=p->conn->minimized;
        set_focus(p);
        if(minimized && !p->conn->minimized) klog("SHELL_RESTORE %d\n",app);
        remember(app);
        return 1;
    }
    launch_t *l=&pending[app];
    if(l->pid) {
        show(app,l->cancel ? "Cancelling":l->slow ? "Still loading":"Loading",0);
        return op!=DESK_NEW_WINDOW && !l->cancel;
    }
    if(apps[app].command==foot_cmd && (!installed(foot_cmd) || !p11_resources(app))) {
        apps[app].command=p11_cmd[app];
        klog("FOOT_FALLBACK missing\n");
    }
    if(apps[app].command==p11_cmd[app] && !p11_resources(app)) {
        if(!fallback[app]) { show(app,"Missing resources",4000); return 0; }
        apps[app].command=fallback[app];
        klog("P11_FALLBACK %d missing\n",app);
    }
    unsigned free_slots=0;
    for(unsigned i=0;i<CLIENTS;i++) free_slots+=clients[i].fd<0;
    int free_links=0;
    for(unsigned i=0;i<LINKS;i++) free_links+=links[i].fd<0;
    if(!free_slots || !free_links) { shell_limit(); return 0; }
    if(!++next_id) ++next_id;
    *l=(launch_t){.id=next_id,.began=kernel_tic_ms(0)};
    trace_start(app,"request");
    procinfo_t info;
    /* Never adopt an untrusted panel or coalesce an explicit new
     * terminal into an existing process. Other cold starts must account
     * for an external launch (e.g. SSH) before the first window maps. */
    int present=app==DESKTOP_APP || op==DESK_NEW_WINDOW ? 0:existing(app,&info);
    if(present<0) { show(app,"Process check failed. Retry",4000); return 0; }
    show(app,"Loading",0);
    if(present) {
        l->pid=info.pid;
        l->uuid=info.uuid;
        trace_start(app,"external");
        return 1;
    }
    if(getentropy(&l->token,sizeof(l->token)) || !l->token) {
        if(app==DESKTOP_APP || (app==SETTINGS_APP && p17_enabled())) { show(app,"Launch token failed. Retry",4000); return 0; }
        l->token=l->id;
    }
    int pid=fork();
    if(!pid) {
        proc_detach();
#ifndef EWWAYD_LEGACY
        if(native_mode) native_child_close();
#endif
        resident_child_close();
        services_child_close();
        input_child_close();
        server_child_close();
        if(child_stdio()) {
            klog("SHELL_STDIO_FAIL\n");
            _exit(1);
        }
        if(open_fonts && app==SETTINGS_APP) setenv("EW_SETTINGS_PAGE","fonts");
        char token[16],id[16];
        snprintf(token,sizeof(token),"%u",l->token);
        snprintf(id,sizeof(id),"%u",l->id);
        if(!setenv("EW_START_TOKEN",token) && !setenv("EW_START_ID",id) &&
           !setenv("EW_APP_ID",ids[app])) proc_exec(apps[app].command);
        klog("SHELL_EXEC_FAIL\n");
        exit(1);
    }
    if(pid<0) {
        trace_start(app,"fork_failed");
        show(app,"Fork failed. Retry",4000);
        klog("SHELL_FORK_FAIL\n");
        return 0;
    } else {
        l->pid=pid;
        l->uuid=proc_get_uuid(pid);
        trace_start(app,"fork");
        klog("SHELL_LAUNCH %d\n",app);
        return 1;
    }
}

static void palette_open(int module);

/* Native menu, Dock, shortcuts, CLI and panel share admission. A
 * successful launch acknowledges a reservation, not the first frame. */
int shell_action(unsigned op,unsigned id) {
    if(!shell_enabled() || shell_blocked() || !id || id>APP_COUNT) return 0;
    int app=(int)id-1;
    /* Treat the P13 panel as a launcher alias in a P15 session, including
     * when the launcher is currently using the native fallback. */
    if(app==DESKTOP_APP && resident_requested()) {
        if(op!=DESK_LAUNCH && op!=DESK_FOCUS) return 0;
        palette_open(RS_LAUNCHER);
        return 1;
    }
    int row=0;
    while(row<row_count && rows[row]!=app) row++;
    if(row==row_count) return 0;
    switch(op) {
    case DESK_LAUNCH:
    case DESK_FOCUS:
    case DESK_NEW_WINDOW:
        return activate(op,app);
    case DESK_PIN:
    case DESK_UNPIN:
        if(app==DESKTOP_APP) return 0;
        if(pinned[app]!=(op==DESK_PIN)) {
            pinned[app]=op==DESK_PIN;
            save_preferences();
            redraw=1;
            klog("SHELL_PIN %d %d\n",app,pinned[app]);
        }
        return 1;
    default:
        return 0;
    }
}

int shell_request(unsigned action) { return shell_action(DESK_LAUNCH,action); }

static void launch(int app) { shell_request(app+1); }

#ifndef EWWAYD_LEGACY
int shell_cli(const char *name) {
    for(int i=0;i<APP_COUNT;i++) {
        if(strcmp(name,strrchr(ids[i],'.')+1)) continue;
        int accepted=0;
        word app=0;
        if(session_query(i+1,&accepted,&app) || app!=(word)i+1 || !accepted) return 1;
        printf("WL_ACCEPTED %s\n",ids[i]);
        return 0;
    }
    return 1;
}
#endif

/* Measure and paint with the same face for each Unicode scalar. Keep
 * labels inside their controls even with proportional fonts. */
static int run(graph_t *g,int x,int y,int width,const char *s,int size,word color,int strong) {
    int used=0;
    x=dp(x); y=dp(y); width=dp(width); size=sp(size);
    strong=strong || theme_current()->font;
    font_t *latin=strong && medium ? medium:font;
    while(*s) {
        unsigned cp=next_codepoint(&s);
        font_t *face=latin;
        if(cp>=0x2e80) {
            font_t *cn=strong ? chinese:wl_cn_pick(regular_cn,chinese,cp);
            if(cn) face=cn;
        }
        if(!face) break;
        unsigned advance;
        font_char_size(cp,face,size,&advance,NULL);
        if((int)advance>width-used) break;
        if(g) graph_draw_unicode_font(g,x+used,y+baseline_shift(latin,face,size),
                                      cp,face,size,color,NULL,NULL);
        used+=advance;
    }
    return used;
}

void shell_heading(graph_t *g,int x,int y,int width,const char *s,int size,word color) {
    run(g,x,y,width,s,size,color,1);
}

void shell_body(graph_t *g,int x,int y,int width,const char *s,int size,word color) {
    run(g,x,y,width,s,size,color,0);
}

void shell_label(graph_t *g,int x,int y,const char *s,int size,word color) {
    run(g,x,y,ui_width()-x,s,size,color,0);
}

void shell_button(graph_t *g,int x,int y,int width,const char *s,int size,word color) {
    int used=ui_logical(run(NULL,0,0,width,s,size,color,1));
    shell_heading(g,x+(width-used)/2,y,width,s,size,color);
}
/* An accent tile preserves the app artwork, including alpha. The hit
 * region and icon slot stay fixed while the visual inset changes. */
static void draw_icon(graph_t *g,graph_t *src,grect_t r) {
    if(!src) return;
    const ew_theme_t *t=theme_current();
    if(t->icons) {
        int d=r.w/9;
        graph_fill_round(g,r.x,r.y,r.w,r.h,r.w/4,t->accent);
        r.x+=d; r.y+=d; r.w-=2*d; r.h-=2*d;
    }
    if(r.w==src->w && r.h==src->h)
        graph_blt_alpha_cpu(src,0,0,r.w,r.h,g,r.x,r.y,r.w,r.h,255);
    else graph_blt_fit_alpha_cpu(src,0,0,src->w,src->h,g,r.x,r.y,r.w,r.h,255);
}

static void image(graph_t *g,int x,int y,graph_t *src) {
    if(src) draw_icon(g,src,(grect_t){dp(x),dp(y),src->w,src->h});
}

void shell_restore(graph_t *g,grect_t r) {
    grect_t screen={0,0,g->w,g->h};
    if(!grect_insect(&screen,&r)) return;
    if(!wall || g->w!=wall->w || g->h!=wall->h) {
        graph_fill_rect(g,r.x,r.y,r.w,r.h,theme_current()->bg);
        return;
    }
    for(int y=r.y;y<r.y+r.h;y++)
        memcpy(g->buffer+y*g->w+r.x,wall->buffer+y*g->w+r.x,r.w*4);
}

void shell_background(graph_t *g) {
    if(wall && g->w==wall->w && g->h==wall->h)
        memcpy(g->buffer,wall->buffer,g->w*g->h*4);
    else graph_clear(g,theme_current()->bg);
}

/* Each setting is scoped to the current session owner. Protocol space
 * numbers are one-based; the WM uses zero-based indexes internally. */
space_record_t shell_layout;
static int space_menu;
static const char *const layouts[]={"Floating","Tile","Scroll","Smart"};

static void spaces_init(void) {
    if(!native_mode || shell_safe || space_load(&shell_layout)) {
        memset(&shell_layout,0,sizeof(shell_layout));
        shell_layout.prefs.count=4;
        if(p17_enabled()) {
            for(int i=0;i<4;i++) shell_layout.prefs.mode[i]=profile==1 ? WM_TILE:WM_SMART;
        } else if(dpi_active()) {
            shell_layout.prefs.mode[1]=WM_SMART;
            shell_layout.prefs.mode[2]=WM_TILE;
            shell_layout.prefs.mode[3]=WM_SCROLL;
        }
    }
    wm_spaces=shell_layout.prefs.count;
    for(int i=0;i<WM_SPACES;i++) {
        wm_modes[i]=shell_layout.prefs.mode[i];
        wm_ratios[i]=shell_layout.prefs.ratio[i];
    }
    klog("P14_PREFS spaces=%d modes=%d,%d,%d,%d ratio=%d,%d,%d,%d\n",
         wm_spaces,wm_modes[0],wm_modes[1],wm_modes[2],wm_modes[3],
         wm_ratios[0],wm_ratios[1],wm_ratios[2],wm_ratios[3]);
}

int shell_default_space(unsigned app) {
    if(!app || app>DESK_APPS) return -1;
    if(restoring && restore_index<resume.count && resume.item[restore_index].id==app)
        return resume.item[restore_index].space;
    unsigned home=shell_layout.prefs.home[app-1];
    return home && home<=(unsigned)wm_spaces ? (int)home-1:-1;
}

void shell_space_info(space_prefs_t *prefs) { *prefs=shell_layout.prefs; }

void shell_save_layout(void) {
    if(!native_mode || shell_safe) return;
    shell_layout.prefs.count=wm_spaces;
    for(int i=0;i<WM_SPACES;i++) {
        shell_layout.prefs.mode[i]=i<wm_spaces ? wm_modes[i]:0;
        shell_layout.prefs.ratio[i]=i<wm_spaces ? wm_ratios[i]:0;
        if(i>=wm_spaces) memset(shell_layout.prefs.names[i],0,SPACE_NAME);
    }
    for(int i=0;i<DESK_APPS;i++)
        if(shell_layout.prefs.home[i]>shell_layout.prefs.count) shell_layout.prefs.home[i]=0;
    if(services_save_spaces(&shell_layout)) services_notify("Workspaces","Preferences not saved");
    redraw=1;
}

int shell_space_action(unsigned op,unsigned arg,const char *name) {
    if(!native_mode || shell_blocked() || wm_overview) return 0;
    switch(op) {
    case DESK_LAYOUT:
        return arg<=WM_SMART && wm_set_mode(arg);
    case DESK_SPACES:
        return arg && arg<=WM_SPACES && wm_set_spaces(arg);
    case DESK_SWITCH:
    case DESK_MOVE:
        if(!arg || arg>(unsigned)wm_spaces || (op==DESK_MOVE && !focus)) return 0;
        wm_switch(arg-1,op==DESK_MOVE);
        return wm_space==(int)arg-1;
    case DESK_DIRECTION:
    case DESK_SWAP: {
        static const int dx[]={-1,0,1,0},dy[]={0,-1,0,1};
        return arg<4 && wm_direction(dx[arg],dy[arg],op==DESK_SWAP);
    }
    case DESK_STEP:
        return arg<2 && wm_step(arg ? 1:-1);
    case DESK_FLOAT:
        return !arg && wm_float_toggle();
    case DESK_ASSIGN: {
        unsigned id=arg>>8,home=arg&255;
        if(!id || id>=EW_APP_desktop || home>(unsigned)wm_spaces) return 0;
        shell_layout.prefs.home[id-1]=home;
        break;
    }
    case DESK_RENAME:
        if(!arg || arg>(unsigned)wm_spaces || !name || !space_name_valid(name)) return 0;
        memcpy(shell_layout.prefs.names[arg-1],name,SPACE_NAME);
        break;
    default: return 0;
    }
    shell_save_layout();
    return 1;
}

/* The four quick switches fit alongside Overview on wide displays.
 * Compact layouts keep all ten destinations in the same popup. */
static int space_button_x(void) {
    return ui_width()>=976 ? 566:ui_width()>=620 ? 146:48;
}

static int space_button_w(void) { return ui_width()>=620 ? 104:74; }

static void spaces_bar(graph_t *g) {
    int width=ui_width(),start=space_button_x(),w=space_button_w();
    if(width>=752) {
        shell_heading(g,284,10,90,"Overview",dpi_active() ? 16:15,bar_ink());
        for(int i=0;i<wm_spaces && i<(width>=976 ? 4:2);i++) {
            char number[4];
            snprintf(number,sizeof(number),"%d",i+1);
            ui_round(g,380+i*46,5,40,bar_height()-10,7,i==wm_space ? chrome_accent():bar_card());
            shell_button(g,380+i*46,10,40,number,dpi_active() ? 16:15,i==wm_space ? theme_current()->on_accent:bar_ink());
        }
    }
    char text[32];
    snprintf(text,sizeof(text),"%d %s",wm_space+1,width<620 ? "WM":layouts[wm_modes[wm_space]]);
    ui_round(g,start,4,w,bar_height()-8,8,space_menu ? chrome_accent():bar_card());
    shell_button(g,start+2,11,w-4,text,15,space_menu ? theme_current()->on_accent:bar_ink());
}

static void space_tile(graph_t *g,int x,int y,int w,int h,const char *label,int selected,int enabled) {
    if(!g) return;
    const ew_theme_t *t=theme_current();
    int d=t->gap/4;
    if(enabled) ui_round(g,x+d,y+d,w-2*d,h-2*d,t->radius,selected ? chrome_accent():t->surface);
    shell_button(g,x+4,y+h/2-10,w-8,label,w<80 ? 14:15,
                 !enabled ? t->muted:selected ? t->on_accent:t->ink);
}

/* Shared paint and hit map. Empty workspaces expose only destinations
 * and layout. Split the number row on narrow touch displays. */
static void spaces_popup(graph_t *g,int x,int y) {
    int w=ui_width()<560 ? ui_width()-12:548;
    int left=ui_width()>=760 ? 184:(ui_width()-w)/2;
    int top=60,indent=w>=480 ? 78:60,span=w-indent-10;
    int split=wm_spaces>5 && span<44*wm_spaces;
    int slots=split ? (wm_spaces+1)/2:wm_spaces;
    int rows[9],n=0;
    for(int j=0;j<=6;j++) {
        if(!focus && (j==2 || j>3)) continue;
        rows[n++]=j;
        if(split && (j==1 || j==2)) rows[n++]=j;
    }
    int row=(ui_height()-68)/n;
    if(row>50) row=50;
    if(row<20 || w<220 || slots<1) {
        if(!g) space_menu=0;
        return;
    }
    static const char *const labels[]={"","Go","Move","Layout","Focus","Swap","Cycle"};
    static const char *const dirs[]={"Left","Up","Right","Down"};
    static const char *const controls[]={"-","+","Close"};
    static const char *const actions[]={"Previous","Next","Toggle float"};
    static const char *const labels_zh[]={"","前往","移动","布局","焦点","交换","切换"};
    static const char *const dirs_zh[]={"左","上","右","下"};
    static const char *const layouts_zh[]={"浮动","平铺","滚动","智能"};
    static const char *const actions_zh[]={"上一项","下一项","切换浮动"};
    int zh=resident_chinese;
    if(g) {
        const ew_theme_t *t=theme_current();
        word ink=t->ink;
        ui_round(g,left-1,54,w+2,n*row+12,t->radius,t->border);
        ui_round(g,left,55,w,n*row+10,t->radius,chrome_paper());
        char title[64];
        snprintf(title,sizeof(title),zh ? "工作区 %d  %s":"Workspace %d  %s",wm_space+1,shell_layout.prefs.names[wm_space]);
        if(ui_width()<752)
            space_tile(g,left+6,top,w-184,row,zh ? "总览":"Overview",0,1);
        else shell_heading(g,left+14,top+row/2-11,w-206,title,17,ink);
        for(int r=1;r<n;r++) {
            int j=rows[r];
            if(rows[r-1]!=j)
                shell_heading(g,left+10,top+r*row+row/2-9,indent-12,zh ? labels_zh[j]:labels[j],14,t->muted);
        }
    }
    x-=left;
    y-=top;
    if(!g && ui_width()<752 && x>=6 && x<w-178 && y>=0 && y<row) {
        space_menu=0;
        wm_toggle();
        return;
    }
    for(int r=0;r<n;r++) {
        int j=rows[r],start=r && rows[r-1]==j ? slots:0;
        int count=j==0 || j==6 ? 3:j<3 ? slots:4;
        int cell=j==0 ? 50:span/count;
        for(int k=0;k<count;k++) {
            int i=start+k;
            if((j==1 || j==2) && i>=wm_spaces) break;
            int u=j==0 ? w-172+i*50:indent+k*cell;
            int width=j==0 && i==2 ? 66:cell;
            int selected=0,enabled=1;
            char number[12];
            const char *text;
            unsigned op=0,arg=i;
            if(!j) {
                text=zh && i==2 ? "关闭":controls[i];
                if(i!=2) {
                    op=DESK_SPACES;
                    arg=wm_spaces+(i ? 1:-1);
                    enabled=arg && arg<=WM_SPACES;
                }
            } else if(j<3) {
                snprintf(number,sizeof(number),"%d",i+1);
                text=number;
                selected=i==wm_space && j==1;
                enabled=i<wm_spaces && (j==1 || focus);
                op=j==1 ? DESK_SWITCH:DESK_MOVE;
                arg=i+1;
            } else if(j==3) {
                text=zh ? layouts_zh[i]:layouts[i];
                selected=wm_modes[wm_space]==i;
                op=DESK_LAYOUT;
            } else if(j<6) {
                text=zh ? dirs_zh[i]:dirs[i];
                enabled=focus!=NULL;
                op=j==4 ? DESK_DIRECTION:DESK_SWAP;
            } else {
                text=zh ? actions_zh[i]:actions[i];
                op=i==2 ? DESK_FLOAT:DESK_STEP;
                if(i==2) { arg=0; enabled=focus!=NULL; }
            }
            if(g) space_tile(g,left+u,top+r*row,width,row,text,selected,enabled);
            else if(x>=u && x<u+width && y>=r*row && y<(r+1)*row) {
                if(!enabled) return;
                space_menu=0;
                if(op && !shell_space_action(op,arg,NULL))
                    show(-1,op==DESK_SPACES ? "Last workspace must be empty":"No matching window",2200);
                if(op==DESK_SPACES) space_menu=1;
                return;
            }
        }
    }
    if(!g) space_menu=0;
}

static void space_contents(graph_t *g,peer_t **layers,int i,int x,int y,int w,int h) {
    ui_rect(g,x,y,w,h,bar_card());
    for(int j=0;j<wm_count;j++) {
        peer_t *p=layers[j];
        connection_t *c=p->conn;
        if(c->workspace!=i || !c->pixels || c->minimized || c->tab_hidden) continue;
        /* Crop the source to the visible portion of a scrolling column. */
        int l=p->x,t=p->y,b=t+(int)p->h,a=l+(int)p->w;
        if(l<0) l=0;
        if(t<0) t=0;
        if(a>desktop_w) a=desktop_w;
        if(b>desktop_h) b=desktop_h;
        if(a<=l || b<=t) continue;
        int dw=dp((a-l)*w/desktop_w),dh=dp((b-t)*h/desktop_h);
        if(!dw || !dh) continue;
        graph_t src={.buffer=c->pixels,.w=p->w,.h=p->h,.clip={0,0,p->w,p->h}};
        graph_blt_fit_cpu(&src,l-p->x,t-p->y,a-l,b-t,g,
                          dp(x+l*w/desktop_w),dp(y+t*h/desktop_h),dw,dh);
    }
}

static void toggle_keys(void);
#include "resident-policy.inc"
static int shell_dock_visible(void) {
    return overlay_module()!=RS_LAUNCHER && p17_dock_visible();
}
#include "touch.h"
enum { TOOL_MENU=1,TOOL_CLIPS,TOOL_CALC,TOOL_PLUGINS,TOOL_SESSION };
static int tool;
static void tools_show(int page);
#include "shortcuts.inc"
#include "tools.inc"
#include "settings.inc"

static void policy_tick(uint64_t now) {
    if(!native_mode) return;
    /* Services and theme are ready by the first policy tick. No plugin
     * commands or samples are produced for a blocked seat. */
    static int initialized;
    if(p17_enabled() && !shell_blocked()) {
        if(!initialized) { plugins_init(); initialized=1; }
        if(plugins_tick()) redraw=1;
    }
    resident_tick(now,shell_blocked());
    if(shell_blocked()) help_open=tool=0;
    palette.changed=0;
    palette_enter();
}

void shell_paint(graph_t *g) {
    const ew_theme_t *t=theme_current();
    const word ink=t->ink,muted=t->muted,paper=chrome_paper();
    dock_layout();
    int mid=ui_width()/2,base=ui_height()-(profile==2 ? 56:50);
    int large=dpi_active();
    unsigned modules=resident_active();
    ui_rect(g,0,0,ui_width(),bar_height(),classic_bar() ? 0xff152539:t->bg);
    if(!(modules&RS_BAR)) {
        image(g,16,(bar_height()-26)/2,logo);
        if(ui_width()>=620) shell_heading(g,50,9,85,"EwokOS",large ? 18:17,bar_ink());
        if(ui_width()>=976) shell_heading(g,145,10,123,"Applications",large ? 16:14,bar_ink());
    }
    resident_paint(g,modules&RS_BAR);
    if(modules&RS_SPACES) resident_paint(g,RS_SPACES);
    else spaces_bar(g);
    if(!(modules&RS_BAR)) {
        panel_bar(g);
        shell_heading(g,ui_width()-235,10,94,ime ? (resident_chinese ? "拼音":"Pinyin"):"ABC",large ? 16:15,classic_bar() ? 0xff8bdccd:theme_current()->focus);
        if(text_enabled(focus) && focus->id[EW_INPUT]) {
            ui_round(g,ui_width()-132,5,120,bar_height()-10,8,soft ? chrome_accent():bar_card());
            shell_button(g,ui_width()-132,11,120,resident_chinese ? (soft ? "收起键盘":"键盘"):(soft ? "Hide keys":"Keyboard"),large ? 16:14,soft ? t->on_accent:bar_ink());
        } else if(desktop_available || resident_requested()) {
            ui_round(g,ui_width()-132,5,120,bar_height()-10,8,chrome_accent());
            shell_button(g,ui_width()-132,11,120,resident_requested() ? "Search":"Desktop",large ? 16:14,t->on_accent);
        } else shell_label(g,ui_width()-120,10,"Wayland",15,bar_ink());
    }
    if(shell_dock_visible() && !(modules&RS_DOCK)) {
        int half=profile==2 ? 40:35,dh=profile==2 ? 80:large ? 68:72;
        if(half_width) ui_round(g,mid-half_width,base-half+4,2*half_width,dh,t->radius*2,chrome_shadow());
        if(half_width) ui_round(g,mid-half_width,base-half,2*half_width,dh,t->radius*2,paper);
        for(int r=0;r<row_count;r++) {
            int i=rows[r];
            if(!dock[i]) continue;
            int x=mid+dock[i];
            peer_t *p=find_app(i);
            if(!app_icon(i)) shell_button(g,x-32,base-8,64,i==1 ? "Calc":apps[i].title,14,ink);
            if(profile==2) draw_icon(g,app_icon(i),ui_bounds(x-28,base-30,56,56));
            else image(g,x-(large ? 24:22),base-(large ? 26:24),app_icon(i));
            if(p && p->conn->minimized) {
                ui_round(g,x-10,base+half-11,8,4,2,0xffcb721b);
                ui_round(g,x+2,base+half-11,8,4,2,0xffcb721b);
            } else if(p) ui_round(g,x-8,base+half-11,16,4,2,p==focus ? chrome_accent():muted);
        }
        if(dock_pages>1) {
            shell_label(g,mid-half_width+20,base-10,"<",20,ink);
            shell_label(g,mid+half_width-34,base-10,">",20,ink);
        }
    }
    if(shell_dock_visible()) resident_paint(g,modules&RS_DOCK);
    if(menu) {
        int paged=next_page(1)!=menu_page;
        int height=paged ? MENU_FOOT+6:88+54*row_count;
        ui_round(g,13,52,296,height,t->radius*2,chrome_shadow());
        ui_round(g,12,48,296,height,t->radius*2,paper);
        const char *section=menu_page==1 ? "DAILY":menu_page==2 ? "ONLINE":"APPLICATIONS";
        shell_heading(g,32,62,254,section,13,muted);
        for(int r=0;r<MENU_ROWS;r++) {
            int i=page_app(menu_page,r),y=92+r*54;
            if(i<0) break;
            peer_t *p=find_app(i);
            image(g,30,y,app_icon(i));
            shell_label(g,84,y+10,i==6 ? "Activity":apps[i].title,17,ink);
            if(p) ui_round(g,18,y+18,8,8,4,p==focus ? chrome_accent():muted);
            if(i==DESKTOP_APP) continue;
            if(apps[i].multi) {
                ui_round(g,198,y,48,44,10,t->surface);
                shell_button(g,198,y+12,48,"New",13,ink);
            }
            ui_round(g,250,y,48,44,10,pinned[i] ? chrome_accent():t->surface);
            shell_button(g,250,y+12,48,pinned[i] ? "Unpin":"Pin",13,pinned[i] ? t->on_accent:ink);
        }
        if(paged) {
            ui_round(g,22,MENU_FOOT,56,44,10,chrome_accent());
            ui_round(g,242,MENU_FOOT,56,44,10,chrome_accent());
            shell_label(g,43,MENU_FOOT+10,"<",18,t->on_accent);
            shell_label(g,263,MENU_FOOT+10,">",18,t->on_accent);
            shell_button(g,78,MENU_FOOT+12,164,"Switch window",14,muted);
        } else shell_label(g,32,99+row_count*54,gk_mode ? "Switch windows":"Alt + Tab     Switch windows",14,muted);
        if(recent_count && ui_width()>=550) {
            ui_round(g,318,48,220,56+54*recent_count,t->radius*2,paper);
            shell_heading(g,338,62,180,"RECENT",13,muted);
            for(int r=0;r<recent_count;r++) {
                int i=recent[r],y=92+r*54;
                image(g,330,y,app_icon(i));
                shell_label(g,382,y+10,i==6 ? "Activity":apps[i].title,14,ink);
            }
        }
    }
    if(message && (modules&RS_OSD)) resident_paint(g,RS_OSD);
    else if(message) {
        int x=mid-210,y=base-98;
        ui_round(g,x,y,420,50,t->radius,classic_bar() ? 0xff152539:t->surface);
        char status[80];
        snprintf(status,sizeof(status),"%s  %s",notice<0 ? "":apps[notice].title,message);
        shell_body(g,x+16,y+15,318,status,15,bar_ink());
        if(notice>=0 && pending[notice].pid && !pending[notice].cancel)
            shell_heading(g,x+340,y+15,76,"Cancel",15,bar_ink());
    }
}

/* The same logical-pixel geometry drives hit testing and painting. */
typedef struct { int x,y,w,h; } keys_t;
static keys_t keyboard_bounds(const grect_t *tile) {
    int w=(ui_width()-24)/10,h=(ui_height()-144)/5;
    if(w>72) w=72;
    if(h>52) h=52;
    if(w<1) w=1;
    if(h<1) h=1;
    int center=ui_width()/2;
    if(tile) {
        int left=ui_logical(tile->x),right=ui_logical(tile->x+tile->w-1)+1;
        int available=left>ui_width()-right ? left:ui_width()-right;
        /* Keep ten 50dp cells, including gaps, or use a bottom inset. */
        if(available>=524) {
            center=left==available ? left/2:right+available/2;
            if(w>(available-24)/10) w=(available-24)/10;
        } else {
            /* An asymmetrical split can leave a wide bottom tile. Place
             * keys above its client when no side can fit ten columns. */
            int y=bar_height()+94,rows=(ui_logical(tile->y)-y-10)/5;
            if(rows>=48) return (keys_t){center-5*w,y,w,rows<h ? rows:h};
        }
    }
    return (keys_t){center-5*w,ui_height()-12-5*h,w,h};
}

int shell_input_height(peer_t *p,grect_t tile,int minimum) {
    if(!soft || p!=focus || !text_enabled(p)) return tile.h;
    keys_t b=keyboard_bounds(&tile);
    if(tile.x>=dp(b.x+10*b.w+8) || tile.x+tile.w<=dp(b.x-8)) return tile.h;
    int space=dp(b.y-96)-tile.y; /* Include the Pinyin strip. */
    if(space<minimum) space=dp(b.y-12)-tile.y;
    return space>=minimum && space<tile.h ? space:tile.h;
}

static keys_t layout(void) {
    return keyboard_bounds(focus && focus->conn->mode==WM_TILED ? &focus->conn->tile:NULL);
}

/* Keep six numbered choices on narrow displays. The top row reserves
 * separate targets for cancellation and paging, never a seventh choice. */
enum { IME_ROW=44, IME_PAGE=54, IME_PAD=12 };
static keys_t candidates(void) {
    keys_t b=layout();
    int w=ui_width()-8;
    if(w>432) w=432;
    return (keys_t){b.x+5*b.w-w/2,soft ? b.y-94:ui_height()-180,w,2*IME_ROW};
}

static int candidate_count(void) {
    return phrase ? 1:(int)strlen(choices)/3;
}

static void draw_candidates(graph_t *g,const ew_theme_t *t) {
    keys_t r=candidates();
    int count=candidate_count(),pages=(count+5)/6,page=offset/18;
    int end=r.x+r.w-IME_PAGE,top=r.y+IME_ROW;
    int radius=t->radius;
    int zh=resident_chinese;
    ui_round(g,r.x,r.y,r.w,r.h-1,radius,t->border);
    ui_round(g,r.x+1,r.y+1,r.w-2,r.h-3,radius ? radius-1:0,t->bg);
    shell_button(g,end,r.y+10,IME_PAGE,zh ? "取消":"Esc",15,t->ink);
    if(pages>1) {
        char label[32];
        snprintf(label,sizeof(label),"%d/%d",page+1,pages);
        end-=2*IME_PAGE;
        shell_button(g,end,r.y+8,IME_PAGE,"<",20,page ? t->ink:t->muted);
        shell_button(g,end+IME_PAGE,r.y+8,IME_PAGE,">",20,page+1<pages ? t->ink:t->muted);
        if(r.w>=350) {
            end-=68;
            shell_button(g,end,r.y+12,68,label,14,t->muted);
        }
    }
    int room=end-r.x-IME_PAD;
    const char *text=composition;
    while(text[1] && run(NULL,0,0,ui_width(),text,17,t->ink,1)>dp(room)) text++;
    shell_heading(g,r.x+IME_PAD,r.y+9,room,text,17,t->ink);
    int width=r.w-2*IME_PAD;
    if(!count) {
        shell_body(g,r.x+IME_PAD,top+10,width,zh ? "回车输入原文":"Enter to insert as typed",15,t->muted);
        return;
    }
    for(int i=0;i<6 && page*6+i<count;i++) {
        int x=r.x+IME_PAD+width*i/6;
        int w=phrase ? width:width*(i+1)/6-width*i/6;
        char item[4]={0},digit[2]={'1'+i,0};
        if(!phrase) memcpy(item,choices+offset+3*i,3);
        if(!i) ui_round(g,x+2,top+1,w-4,IME_ROW-5,radius,t->accent);
        shell_button(g,x+2,top+11,18,digit,13,i ? t->muted:t->on_accent);
        shell_button(g,x+18,top+6,w-20,phrase ? choices:item,w<55 ? 16:20,i ? t->ink:t->on_accent);
    }
}

static void toggle_keys(void) {
    if(!text_enabled(focus) || !focus->id[EW_INPUT]) return;
    soft=!soft;
    shift=menu=0;
    redraw=1;
}

static const char *const caps[5][10]={
    {"1","2","3","4","5","6","7","8","9","0"},
    {"q","w","e","r","t","y","u","i","o","p"},
    {"a","s","d","f","g","h","j","k","l","Del"},
    {"Shift","z","x","c","v","b","n","m","é","🙂"},
    {"中英",",",".","Space",NULL,NULL,NULL,"Enter",NULL,"Hide"}
};

/* Shared with the resident TSX bar. Keep legacy slots while a single
 * module falls back, so no native target can overlap the resident. */
static int unified_bar(void) {
    return ui_width()>=352 && (resident_active()&(RS_BAR|RS_SPACES))==(RS_BAR|RS_SPACES);
}

void shell_overlay_paint(graph_t *g) {
    if(!shell_enabled()) return;
    if(p17_enabled() && !shell_blocked()) {
        if(tool) { tools_panel(g); return; }
        if(p17_context_paint(g)) return;
        if(help_open) { guide_paint(g); return; }
        if(!wm_full_at(0,0)) {
            const ew_theme_t *t=theme_current();
            int center=unified_bar() ? 22:ui_width()<620 ? 148:ui_width()<976 ? 130:33;
            if(unified_bar()) {
                int cy=bar_height()/2;
                graph_circle(g,dp(center),dp(cy),dp(10),dp(1),bar_ink());
                shell_button(g,center-10,cy-10,20,"?",14,bar_ink());
            } else {
                ui_circle(g,center,bar_height()-11,10,t->accent);
                shell_button(g,center-10,bar_height()-21,20,"?",14,t->on_accent);
            }
        }
    }
    if(palette.overlay) { resident_paint(g,palette.overlay); return; }
    if(space_menu) { spaces_popup(g,0,0); return; }
    if(panel_open()) { panel_paint(g); return; }
    if(!menu && !soft && !*composition && !wm_full_at(0,0) && !wm_overview)resident_tooltip(g);
    if(!text_enabled(focus)) return;
    const ew_theme_t *t=theme_current();
    if(*composition) draw_candidates(g,t);
    if(!soft) return;
    keys_t b=layout();
    int radius=t->radius;
    ui_round(g,b.x-8,b.y-7,10*b.w+16,5*b.h+14,radius,t->border);
    ui_round(g,b.x-7,b.y-6,10*b.w+14,5*b.h+12,radius ? radius-1:0,t->bg);
    for(int j=0;j<5;j++) for(int i=0;i<10;i++) {
        const char *key=caps[j][i];
        if(!key) continue;
        int x=b.x+i*b.w,y=b.y+j*b.h;
        int span=j==4 && i==3 ? 4:j==4 && i==7 ? 2:1;
        int accent=(j==3 && !i && shift) || (j==4 && ((!i && ime) || i==7));
        int action=(j==3 && !i) || (j==2 && i==9) || (j==4 && (!i || i==9));
        int held=held_key==1+j*10+i;
        word fill=held ? t->selection:accent ? t->accent:action ? t->bg:t->surface;
        word ink=held ? ew_selection_ink(t):accent ? t->on_accent:t->ink;
        if(!ew_contrast(fill,ink,45)) ink=ew_auto_ink(fill);
        int edge=action || held || t->id==EW_CONTRAST;
        if(edge) ui_round(g,x+3,y+3,span*b.w-6,b.h-6,radius,held ? t->focus:t->border);
        int d=3+edge;
        ui_round(g,x+d,y+d,span*b.w-2*d,b.h-2*d,radius ? radius-edge:0,fill);
        int mid=x+span*b.w/2,base=y+b.h/2;
        if(j==3 && i==9) {
            graph_circle(g,dp(mid),dp(base),dp(12),dp(2),ink);
            ui_circle(g,mid-4,base-3,2,ink);
            ui_circle(g,mid+4,base-3,2,ink);
            ui_rect(g,mid-4,base+5,9,2,ink);
            ui_rect(g,mid-6,base+3,2,2,ink);
            ui_rect(g,mid+5,base+3,2,2,ink);
            continue;
        }
        if(j==4 && !i) key=ime ? "拼音":"ABC";
        if(resident_chinese) {
            if(j==3 && !i) key="大写";
            if(j==2 && i==9) key="删除";
            if(j==4 && i==3) key="空格";
            if(j==4 && i==7) key="回车";
            if(j==4 && i==9) key="收起";
        }
        char upper[2]={0};
        if(shift && key[0]>='a' && key[0]<='z' && !key[1]) {
            upper[0]=key[0]-32;
            key=upper;
        }
        int size=action || span>1 ? 16:20,width=span*b.w-8;
        while(size>10 && run(NULL,0,0,ui_width(),key,size,ink,1)>dp(width)) size--;
        shell_button(g,x+4,base-ui_logical(sp(size))/2-2,width,key,size,ink);
    }
}

static int keyboard_hit(int x,int y) {
    if(!shell_enabled() || !text_enabled(focus)) return 0;
    if(*composition) {
        keys_t r=candidates();
        if(y>=r.y && y<r.y+r.h && x>=r.x && x<r.x+r.w) return 1;
    }
    keys_t b=layout();
    return soft && y>=b.y-7 && y<b.y+5*b.h+7 && x>=b.x-8 && x<b.x+10*b.w+8;
}

int shell_overlay_hit(int x,int y) {
    if(p17_enabled() && (p17_context_open() || p17_help_visible())) return 1;
    if(palette.overlay) return 1;
    if(resident_active() && !wm_full_at(x,y)) {
        int u=ui_logical(x),v=ui_logical(y),op,arg;
        if(v<bar_height()) return 1;
        if(shell_dock_visible() && v>=ui_height()-100 && (resident_active()&RS_DOCK) &&
           resident_hit(RS_DOCK,u,v,&op,&arg)) return 1;
        if(message && v>=ui_height()-156 && v<ui_height()-104 && (resident_active()&RS_OSD) &&
           resident_hit(RS_OSD,u,v,&op,&arg)) return 1;
    }
    return pressed || menu || space_menu || panel_open() || keyboard_hit(ui_logical(x),ui_logical(y));
}

int p17_dock_at(int x,int y) {
    if(!shell_dock_visible() || shell_blocked() || menu || space_menu || panel_open() ||
       overlay_module() || p17_help_visible() || wm_full_at(x,y)) return 0;
    x=ui_logical(x); y=ui_logical(y);
    if(keyboard_hit(x,y) || y<ui_height()-100) return 0;
    if(resident_active()&RS_DOCK) {
        int op,arg;
        return resident_hit(RS_DOCK,x,y,&op,&arg)>0 && op==RA_LAUNCH ? arg:0;
    }
    dock_layout();
    int u=x-ui_width()/2;
    if(y<ui_height()-(profile==2 ? 96:85) || y>=ui_height()-(profile==2 ? 16:13) || u < -half_width || u>=half_width ||
       (dock_pages>1 && (u<50-half_width || u>=half_width-50))) return 0;
    for(int i=0;i<APP_COUNT;i++)
        if(dock[i] && u-dock[i]>=-35 && u-dock[i]<35) return i+1;
    return 0;
}

static void tap_key(int x,int y) {
    keys_t b=layout();
    if(*composition) {
        keys_t r=candidates();
        if(y>=r.y && y<r.y+r.h) {
            int u=x-r.x;
            if(y<r.y+IME_ROW) {
                if(u>=r.w-IME_PAGE) shell_key(1,1,0);
                else if(candidate_count()>6 && u>=r.w-3*IME_PAGE)
                    shell_key(u<r.w-2*IME_PAGE ? 12:13,1,0);
            } else if(*choices && u>=IME_PAD && u<r.w-IME_PAD) {
                int i=((u-IME_PAD+1)*6-1)/(r.w-2*IME_PAD);
                shell_key(2+(phrase ? 0:i),1,0);
            }
            return;
        }
    }
    if(!soft || x<b.x || y<b.y || x>=b.x+10*b.w || y>=b.y+5*b.h) return;
    int i=(x-b.x)/b.w,j=(y-b.y)/b.h;
    key_until=kernel_tic_ms(0)+70;
    held_key=1+j*10+(j==4 && i>=3 && i<9 ? (i<7 ? 3:7):i);
    if(j==3 && !i) { shift=!shift; return; }
    if(j==4 && i==9) { toggle_keys(); return; }
    if(j==4 && !i) { shell_key(57,1,4); return; }
    if(j==2 && i==9) {
        if(!shell_key(14,1,0)) text_action(focus,14);
        return;
    }
    if(j==4 && i>=7) {
        if(!shell_key(28,1,0)) text_action(focus,28);
        return;
    }
    if(j==4 && i>=3) {
        if(!shell_key(57,1,0)) text_commit(focus," ");
        return;
    }
    const char *key=caps[j][i];
    if(key[0]>='a' && key[0]<='z') {
        if(!shift && ime) {
            for(unsigned c=0;c<sizeof(letters);c++) if(letters[c]==key[0]) {
                shell_key(c,1,0);
                return;
            }
        }
        if(shift) {
            if(*composition) shell_key(57,1,0);
            char upper[2]={key[0]-32,0};
            shift=0;
            text_commit(focus,upper);
            return;
        }
    }
    if(j==0 && *composition && i<6) { shell_key(2+i,1,0); return; }
    if(*composition) shell_key(57,1,0);
    text_commit(focus,key);
}

int shell_mouse(int x,int y,int down) {
    if(p17_enabled() && p17_context_mouse(x,y,down)) return 1;
    x=ui_logical(x); y=ui_logical(y);
    if(down>0) dock_layout();
    if(resident_active() && !pressed) {
        unsigned mask=tool || help_open || space_menu || menu || panel_open() || keyboard_hit(x,y) ? 0:
            palette.overlay ? (unsigned)palette.overlay:y<bar_height() ? RS_BAR|RS_SPACES:
            shell_dock_visible() && y>=ui_height()-100 ? RS_DOCK:0;
        resident_pointer(mask,x,y,down);
    }
    if(pressed) { if(down<0) pressed=0; return 1; }
    if(p17_enabled()) {
        if(tool) {
            if(down>=0) tools_pointer(x,y,down);
            return 1;
        }
        if(guide_hit(x,y,down)) return 1;
        /* Preserve the compact launcher on the logo at 640dp. */
        int help_x=unified_bar() ? 0:ui_width()<620 ? 126:ui_width()<976 ? 102:0;
        if(down>0 && x>=help_x && x<help_x+44 && y>=0 && y<bar_height()) {
            p17_action(P17_HELP);
            pressed=1;
            return 1;
        }
    }
    if(space_menu) {
        if(down>0) { spaces_popup(NULL,x,y); pressed=redraw=1; }
        return 1;
    }
    unsigned modules=resident_active();
    if(palette.overlay) {
        if(down>0) { palette_click(palette.overlay,x,y); pressed=!shell_blocked(); }
        return 1;
    }
    if(!menu && !panel_open() && modules && down>0 && y>=0 && y<bar_height()) {
        int spaces=(x>=space_button_x() && x<space_button_x()+space_button_w()) ||
                   (ui_width()>=752 && x>=378 && x<(ui_width()>=976 ? 566:470));
        int module=unified_bar() ? RS_BAR|RS_SPACES:spaces ? RS_SPACES:RS_BAR;
        if(modules & module) {
            palette_click(module,x,y);
            pressed=!shell_blocked();
            return 1;
        }
    }
    if(down>0 && panel_mouse(x,y)) {
        if(panel_history() && (modules&RS_NOTICES)) palette_open(RS_NOTICES);
        else if(panel_open() && !panel_history() && (modules&RS_CONTROL)) palette_open(RS_CONTROL);
        if(*composition && text_enabled(focus)) text_preedit(focus,"");
        menu=soft=0;
        shell_text_reset();
        pressed=!lock_active();
        return 1;
    }
    if(panel_open()) return 1;
    if(keyboard_hit(x,y)) {
        if(down>0) { tap_key(x,y); pressed=redraw=1; }
        return 1;
    }
    if(profile==1 && !menu && (y>=ui_height()-4 || (dock_until && y>=ui_height()-88)))
        p17_dock_show();
    if(down<=0) return 0;
    if(y>=0 && y<bar_height() && x>=ui_width()-132 && x<ui_width() && text_enabled(focus) && focus->id[EW_INPUT]) {
        toggle_keys();
        pressed=1;
        return 1;
    }
    if((desktop_available || resident_requested()) && y>=0 && y<bar_height() && x>=ui_width()-132 && x<ui_width()) {
        launch(DESKTOP_APP);
        pressed=1;
        return 1;
    }
    if(native_mode && y>=0 && y<bar_height() && x>=space_button_x() && x<space_button_x()+space_button_w()) {
        if(*composition && text_enabled(focus)) text_preedit(focus,"");
        shell_text_reset();
        menu=soft=0;
        space_menu=pressed=redraw=1;
        return 1;
    }
    if(ui_width()>=752 && y>=0 && y<bar_height() && x>=270 && x<(ui_width()>=976 ? 562:470)) {
        menu=0;
        if(x<378) wm_toggle();
        else if((x-378)/46<wm_spaces) wm_switch((x-378)/46,0);
        pressed=redraw=1;
        return 1;
    }
    if(!menu && message && !*composition && y>=ui_height()-156 && y<ui_height()-104 &&
       (modules&RS_OSD) && palette_click(RS_OSD,x,y)) {
        pressed=1;
        return 1;
    }
    if(!(modules&RS_OSD) && message && !*composition && y>=ui_height()-148 && y<ui_height()-98 &&
       x>=ui_width()/2-210 && x<ui_width()/2+210) {
        if(notice>=0 && pending[notice].pid) {
            if(x>=ui_width()/2+110) cancel_start();
        } else if(notice>=0) launch(notice);
        else show(-1,NULL,0);
        pressed=1;
        return 1;
    }
    if(y>=0 && y<bar_height() && x>=ui_width()-248 && x<ui_width()-140) {
        shell_key(57,1,4);
    } else if(y>=0 && y<bar_height() && x>=0 && x<270) {
        if(*composition && text_enabled(focus)) text_preedit(focus,"");
        shell_text_reset();
        soft=0;
        if(modules&RS_LAUNCHER) {
            palette_open(RS_LAUNCHER);
            pressed=1;
            return 1;
        }
        menu_page=0;
        menu=!menu;
        klog("SHELL_MENU %d\n",menu);
    } else if(menu) {
        menu=0;
        if(x>=12 && x<308 && y>=92) {
            int i=page_app(menu_page,(y-92)/54);
            if(y>=MENU_FOOT && y<MENU_FOOT+44 && next_page(1)!=menu_page) {
                if(x<85 || x>=235) {
                    menu_page=next_page(x<85 ? -1:1);
                    menu=1;
                    klog("SHELL_PAGE %d\n",menu_page+1);
                } else shell_cycle();
            } else if(i>=0 && i!=DESKTOP_APP && x>=246) {
                shell_action(pinned[i] ? DESK_UNPIN:DESK_PIN,i+1);
                menu=1;
            } else if(i>=0 && apps[i].multi && x>=198) shell_action(DESK_NEW_WINDOW,i+1);
            else if(i>=0) launch(i);
            else if(next_page(1)==menu_page && y<136+54*row_count) shell_cycle();
        }
        else if(ui_width()>=550 && x>=318 && x<538 && y>=92 && y<92+54*recent_count) {
            int i=recent[(y-92)/54];
            klog("SHELL_RECENT %d\n",i);
            launch(i);
        }
    } else if(!shell_dock_visible()) return 0;
    else if(modules&RS_DOCK) {
        if(y<ui_height()-100 || !palette_click(RS_DOCK,x,y)) return 0;
    } else if(y>=ui_height()-(profile==2 ? 96:85) && y<ui_height()-(profile==2 ? 16:13) &&
              x>=ui_width()/2-half_width && x<ui_width()/2+half_width) {
        int u=x-ui_width()/2;
        if(dock_pages>1 && (u<50-half_width || u>=half_width-50)) {
            dock_page=(dock_page+(u<0 ? -1:1)+dock_pages)%dock_pages;
            klog("SHELL_DOCK_PAGE %d\n",dock_page+1);
        } else for(int r=0;r<row_count;r++) {
            int i=rows[r],dx=u-dock[i];
            if(dock[i] && dx>=-35 && dx<35) { launch(i); break; }
        }
    }
    else return 0;
    redraw=pressed=1;
    return 1;
}

void shell_text_reset(void) {
    composition[0]=0;
    choices="";
    offset=phrase=shift=held_key=0;
    redraw=1;
}

void shell_focus(peer_t *p) {
    if(palette.overlay || wm_overview) palette_clear();
    space_menu=0;
    panel_close();
    if(!p) pressed=0;
    if(p && window_app(p->conn)) remember((int)window_app(p->conn)-1);
    shell_text_reset();
    soft=0;
    menu=0;
    redraw=1;
}

int shell_key(unsigned code,int down,unsigned mods) {
    if(!shell_enabled() || !down) return 0;
    if(p17_enabled() && p17_context_key(code,down,mods)) return 1;
    if(tool) return tools_key(code,mods);
    if(shortcut_key(code,mods)) return 1;
    if(tools_key(code,mods)) return 1;
    if(palette_key(code,mods)) return 1;
    if(space_menu) { space_menu=0; redraw=1; if(code==1) return 1; }
    if(panel_open()) { panel_close(); return 1; }
    if(code==37 && (mods&12)==12) { toggle_keys(); return 1; }
    /* F2-F8 launch desktop tools and F11 normally toggles fullscreen.
     * Route bare function keys to a focused Foot PTY, after explicit desktop
     * bindings. The original terminal shares its app ID, so check the live
     * process and generation rather than a title or the preferred launcher. */
    if(!mods && !menu && focus && ((code>=60 && code<=66) || code==87)) {
        connection_t *c=focus->conn;
        if(!c->app && c->owner)c=c->owner;
        procinfo_t info;
        if(c->app==EW_APP_terminal && c->app_uuid &&
           !proc_info(c->app_pid,&info) && live(&info) && info.uuid==c->app_uuid &&
           !strcmp(info.cmd,"/bin/foot"))return 0;
    }
    if(wm_key(code,mods)) return 1;
    if((mods&8) && code==15) { shell_cycle(); return 1; }
    for(int r=0;r<row_count;r++)
        if(rows[r]<FIRST_DAILY && code==60u+rows[r]) { launch(rows[r]); return 1; }
    if(code==1 && menu) { menu=0; redraw=1; return 1; }
    if(code==1 && !*composition && notice>=0 && pending[notice].pid) { cancel_start(); return 1; }
    if((mods&4) && code==57) {
        ime=!ime;
        composition[0]=0;
        lookup();
        klog("IME_MODE %d\n",ime);
        return 1;
    }
    if(!ime || !text_enabled(focus) || (mods&(4|8|64))) return 0;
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

/* wm_card reserves the last 80 dp even with many windows. Keep empty
 * workspaces visible and selectable alongside the live previews. */
static grect_t space_preview(int i) {
    int cell=(ui_width()-16)/wm_spaces;
    if(cell>144) cell=144;
    return (grect_t){(ui_width()-cell*wm_spaces)/2+i*cell,ui_height()-74,cell,66};
}

int shell_pick_space(int x,int y) {
    if(!wm_overview || shell_blocked()) return 0;
    if(resident_active()&RS_OVERVIEW) {
        if(y>=0 && y<bar_height()) {
            /* The bar remains visible in Overview. Exit the modal layer
             * before resolving the bar action (including native modules). */
            wm_toggle();
            if(unified_bar() && p17_enabled() && x<44) { p17_action(P17_HELP); return 1; }
            if(!unified_bar() && x>=270 && x<378 && ui_width()>=752) return 1;
            int op,arg;
            if(resident_hit(RS_BAR|RS_SPACES,x,y,&op,&arg)>0) {
                if(op!=RA_OPEN || arg!=RS_OVERVIEW) palette_action(op,arg);
            }
            else if(!(resident_active()&RS_BAR) || !(resident_active()&RS_SPACES)) {
                shell_mouse(dp(x),dp(y),1);
                shell_mouse(dp(x),dp(y),-1);
            }
            return 1;
        }
        return palette_click(RS_OVERVIEW,x,y);
    }
    for(int i=0;i<wm_spaces;i++) {
        grect_t r=space_preview(i);
        if(x>=r.x && x<r.x+r.w && y>=r.y && y<r.y+r.h) {
            wm_switch(i,0);
            return 1;
        }
    }
    return 0;
}

static void space_previews(graph_t *g) {
    peer_t *layers[CLIENTS];
    wm_layers(layers);
    for(int i=0;i<wm_spaces;i++) {
        grect_t r=space_preview(i);
        if(r.w<16) continue;
        ui_round(g,r.x+2,r.y,r.w-4,r.h,8,i==wm_space ? chrome_accent():bar_card());
        char caption[40];
        snprintf(caption,sizeof(caption),"%d %s",i+1,shell_layout.prefs.names[i]);
        shell_heading(g,r.x+7,r.y+44,r.w-12,caption,14,i==wm_space ? theme_current()->on_accent:bar_ink());
        int x=r.x+6,y=r.y+4,w=r.w-12,h=38;
        space_contents(g,layers,i,x,y,w,h);
    }
}

void shell_overview(graph_t *g) {
    if(resident_active()&RS_OVERVIEW) { resident_paint(g,RS_OVERVIEW); return; }
    ui_rect(g,0,0,ui_width(),ui_height(),classic_bar() ? 0xff122138:theme_current()->bg);
    space_previews(g);
    shell_heading(g,48,24,ui_width()-180,"Windows   /   Choose a window to restore it",20,bar_ink());
    shell_heading(g,ui_width()-120,26,100,"Close",17,classic_bar() ? 0xff8bdccd:theme_current()->focus);
    for(int i=0;i<wm_count;i++) {
        peer_t *p=wm_stack[i];
        connection_t *c=p->conn;
        grect_t r=wm_card(i);
        if(r.w<=0 || r.h<=0) continue;
        ui_round(g,r.x,r.y,r.w,r.h,12,c->minimized ? chrome_paper():bar_card());
        if(r.w<48 || r.h<56) continue;
        int w=r.w-20,h=r.h-44;
        if(w*(int)p->h>h*(int)p->w) w=h*p->w/p->h;
        else h=w*p->h/p->w;
        graph_t src={.buffer=c->pixels,.w=p->w,.h=p->h,.clip={0,0,p->w,p->h}};
        graph_blt_fit_cpu(&src,0,0,p->w,p->h,g,dp(r.x+(r.w-w)/2),dp(r.y+34+(r.h-44-h)/2),dp(w),dp(h));
        char caption[96];
        snprintf(caption,sizeof(caption),"%d  %s%s",c->workspace+1,c->minimized ? "[-] ":"",
                 shell_window_title(c));
        shell_heading(g,r.x+10,r.y+8,r.w-20,caption,15,c->minimized ? theme_current()->ink:bar_ink());
    }
}
