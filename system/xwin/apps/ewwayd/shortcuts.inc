/* P17 desktop commands. Input and help always consult the same live map.
 * Only matching key presses are consumed, leaving released keys and IME
 * composition to the existing seat machinery. */
#include "shortcuts.h"
static keymap_t bindings;
static int help_open,help_row,guide_over=-1;
static char key_notice[96];
static const unsigned char guide[]={
    P17_TERMINAL,P17_EDITOR,P17_NEW_TERMINAL,P17_SHRINK,P17_GROW,P17_PREV,P17_NEXT,P17_SMART,
    P17_DESKTOP,P17_TABLET,P17_HYBRID,P17_TITLES,P17_FLOAT,P17_CYCLE,P17_CLOSE,P17_DOCK,
    P17_LAUNCHER,P17_OVERVIEW,P17_SHOW_DESKTOP,P17_NOTICES,P17_CONTROL,P17_KEYBOARD,P17_RELOAD,P17_HELP
};
#define GUIDE_COUNT ((int)sizeof(guide))
#define TR(en,zh) (resident_chinese ? (zh):(en))
int p17_help_visible(void) { return help_open || tool; }
void p17_bindings(keymap_t *out) { *out=bindings; }

static int reload_keys(void) {
    keymap_t draft;
    session_info_t user;
    char path[160],data[2049];
    struct stat st;
    int a=0,b=0;
    shortcut_defaults(&draft);
    if(!prefs_home(&user)) goto reject;
    int n=snprintf(path,sizeof(path),"%s/.config/ewdesktop/keyboard.json",user.home);
    if(n<1 || n>=(int)sizeof(path)) goto reject;
    if(!lstat(path,&st)) {
        if(!S_ISREG(st.st_mode) || st.st_uid!=getuid() || st.st_size<2 || st.st_size>=(int)sizeof(data)) goto reject;
        int fd=open(path,O_RDONLY|O_NONBLOCK);
        if(fd<0) goto reject;
        n=read(fd,data,sizeof(data));
        close(fd);
        if(n<=0 || n!=(int)st.st_size || n>=(int)sizeof(data) || memchr(data,0,n)) goto reject;
        data[n]=0;
        if(!shortcut_parse(data,&draft,&a,&b)) goto reject;
    }
    bindings=draft;
    key_notice[0]=0;
    klog("P17_KEYS accepted\n");
    return 1;
reject:
    if(b) snprintf(key_notice,sizeof(key_notice),"%s %s / %s",TR("Conflict","冲突"),shortcuts[a].name,shortcuts[b].name);
    else snprintf(key_notice,sizeof(key_notice),"%s %s",TR("Invalid","无效"),a ? shortcuts[a].name:"keyboard.json");
    klog("P17_KEYS rejected a=%d b=%d\n",a,b);
    return 0;
}

void p17_shortcuts_init(void) {
    shortcut_defaults(&bindings);
    if(p17_enabled()) reload_keys();
}

static void adjust_divider(int delta) {
    int ratio=wm_ratios[wm_space];
    ratio=(ratio ? ratio:500)+delta;
    wm_ratios[wm_space]=ratio<100 ? 100:ratio>900 ? 900:ratio;
    wm_reflow(focus);
    shell_save_layout();
    klog("P14_RATIO space=%d ratio=%d\n",wm_space+1,wm_ratios[wm_space]);
}

int p17_action(int action) {
    if(!p17_enabled() || shell_blocked() || action<1 || action>=P17_ACTION_LIMIT) return 0;
    int old=help_open;
    help_open=0;
    p17_context_dismiss();
    redraw=1;
    klog("P17_ACTION %s\n",shortcuts[action].name);
    if(action==P17_HELP && old) return 1;
    int target=action==P17_OVERVIEW ? RS_OVERVIEW:action==P17_NOTICES ? RS_NOTICES:
               action==P17_CONTROL ? RS_CONTROL:action==P17_LAUNCHER ? RS_LAUNCHER:0;
    if(target) {
        palette_open(overlay_module()==target ? 0:target);
        return 1;
    }
    if(action==P17_RELOAD) {
        int ok=reload_keys();
        if(!ok || old) help_open=1;
        if(ok && old) strcpy(key_notice,TR("Shortcuts reloaded","已重新加载"));
        return ok;
    }
    if(overlay_module() || menu || panel_open() || space_menu) palette_open(0);
    switch(action) {
    case P17_HELP:
        help_row=0; help_open=1; guide_over=-1;
        break;
    case P17_PREV: case P17_NEXT:
        wm_switch((wm_space+wm_spaces+(action==P17_NEXT ? 1:-1))%wm_spaces,0);
        break;
    case P17_SHOW_DESKTOP:
        for(int i=0;i<wm_count && focus;i++) scene_state(focus,13);
        break;
    case P17_DOCK: p17_dock_show(); break;
    case P17_DESKTOP: return p17_mode(1);
    case P17_TABLET: return p17_mode(2);
    case P17_HYBRID: return p17_mode(0);
    case P17_TITLES: p17_titles_toggle(); break;
    case P17_TERMINAL: return shell_action(DESK_LAUNCH,EW_APP_terminal);
    case P17_EDITOR: return shell_action(DESK_LAUNCH,EW_APP_editor);
    case P17_NEW_TERMINAL: return shell_action(DESK_NEW_WINDOW,EW_APP_terminal);
    case P17_SHRINK: case P17_GROW:
        if(!wm_modes[wm_space] || wm_modes[wm_space]==WM_SCROLL) return 0;
        adjust_divider(action==P17_GROW ? 50:-50); break;
    case P17_FLOAT: return wm_float_toggle();
    case P17_SMART: return wm_set_mode(WM_SMART);
    case P17_CYCLE: shell_cycle(); break;
    case P17_CLOSE: if(!focus) return 0; palette_action(RA_CLOSE,0); break;
    case P17_KEYBOARD: toggle_keys(); break;
    default: return 0;
    }
    return 1;
}

static int guide_rows(void) {
    int rows=(ui_height()-200)/52;
    return rows<1 ? 1:rows>8 ? 8:rows;
}
static int guide_top(void) { return (ui_height()-guide_rows()*52)/2-26; }
static int guide_width(void) { return ui_width()>608 ? 576:ui_width()-24; }
static void guide_page(int delta) {
    int rows=guide_rows(),pages=(GUIDE_COUNT+rows-1)/rows;
    help_row=(help_row/rows+delta+pages)%pages*rows;
    redraw=1;
}
static void panel_frame(graph_t *g,int x,int y,int w,int h) {
    const ew_theme_t *t=theme_current();
    ui_round(g,x,y+5,w,h,t->radius,chrome_shadow());
    ui_round(g,x-1,y-1,w+2,h+2,t->radius+1,t->border);
    ui_round(g,x,y,w,h,t->radius,t->bg);
    ui_round(g,x+9,y+15,3,20,1,t->accent);
}

static void panel_action(graph_t *g,int x,int y,int w,const char *label,int over) {
    const ew_theme_t *t=theme_current();
    if(over) ui_round(g,x+1,y+1,w-2,42,t->radius,t->focus);
    ui_round(g,x+3,y+3,w-6,38,t->radius,t->surface);
    shell_button(g,x+4,y+12,w-8,label,w<90 ? 14:15,t->ink);
}

static int guide_tabs(int w) {
    return w>=422 ? w-390:12;
}

static int guide_tab_width(int w) {
    return w>=422 ? 100:(w-24)/3;
}

/* Return a shared row, tab or footer index. Decorative gaps do not activate
 * their nearest command, and a click on the instructions stays in Help. */
enum { GUIDE_HEAD=32,GUIDE_FOOT=35,GUIDE_OUT=38 };
static int guide_target(int x,int y) {
    int w=guide_width(),left=(ui_width()-w)/2,rows=guide_rows(),top=guide_top();
    x-=left;
    y-=top;
    if(x<0 || x>=w || y< -76 || y>=rows*52+60) return GUIDE_OUT;
    int tab=guide_tabs(w),cell=guide_tab_width(w);
    if(y>=-74 && y< -30 && x>=tab && x<tab+cell*3) return GUIDE_HEAD+(x-tab)/cell;
    if(y<0) return -1;
    if(y>=rows*52) {
        if(y>=rows*52+48) return -1;
        return GUIDE_FOOT+x*3/w;
    }
    int index=help_row/rows*rows+y/52;
    return index<GUIDE_COUNT ? index:-1;
}

static int guide_hit(int x,int y,int down) {
    if(!help_open) return 0;
    int hit=guide_target(x,y);
    if(hit!=guide_over) { guide_over=hit; redraw=1; }
    if(down<=0) return 1;
    pressed=redraw=1;
    if(hit==GUIDE_HEAD) tools_show(TOOL_SESSION);
    else if(hit==GUIDE_HEAD+1) tools_show(TOOL_PLUGINS);
    else if(hit==GUIDE_HEAD+2) tools_show(TOOL_MENU);
    else if(hit==GUIDE_FOOT) guide_page(-1);
    else if(hit==GUIDE_FOOT+2) guide_page(1);
    else if(hit==GUIDE_OUT || hit==GUIDE_FOOT+1) help_open=0;
    else if(hit>=0 && hit<GUIDE_COUNT) p17_action(guide[hit]);
    return 1;
}

static void guide_paint(graph_t *g) {
    const ew_theme_t *t=theme_current();
    int rows=guide_rows(),top=guide_top(),w=guide_width(),left=(ui_width()-w)/2;
    panel_frame(g,left,top-76,w,rows*52+136);
    if(w>480) shell_heading(g,left+18,top-60,w-414,TR("Shortcuts","快捷键"),18,t->ink);
    int tab=guide_tabs(w),cell=guide_tab_width(w);
    const char *sections[]={TR("Session","会话"),TR("Plugins","插件"),TR("Tools","工具")};
    for(int j=0;j<3;j++)
        panel_action(g,left+tab+j*cell,top-74,cell,sections[j],guide_over==GUIDE_HEAD+j);
    char page[20];
    snprintf(page,sizeof(page),"%d / %d",help_row/rows+1,(GUIDE_COUNT+rows-1)/rows);
    if(w>=422) shell_button(g,left+w-90,top-62,82,page,15,t->muted);
    const char *mode=p17_mode_current()==1 ? TR("Desktop","桌面"):
                     p17_mode_current()==2 ? TR("Tablet","平板"):TR("Hybrid","混合");
    char line[100];
    snprintf(line,sizeof(line),"%s   %s",w<422 ? page:mode,TR("Enter to run   Esc to close","回车执行   Esc 关闭"));
    shell_body(g,left+16,top-26,w-32,*key_notice ? key_notice:line,14,t->muted);
    for(int j=0;j<rows;j++) {
        int i=help_row/rows*rows+j;
        if(i>=GUIDE_COUNT) break;
        int id=guide[i],y=top+52*j,active=i==help_row;
        word ink=active ? t->on_accent:t->ink;
        if(i==guide_over) ui_round(g,left+6,y,w-12,52,t->radius,t->focus);
        if(active || i==guide_over) ui_round(g,left+8,y+2,w-16,48,t->radius,active?t->accent:t->surface);
        else if(j) ui_rect(g,left+18,y,w-36,1,t->border);
        shell_heading(g,left+18,y+15,w/2-20,resident_chinese ? shortcuts[id].zh:shortcuts[id].en,w<422 ? 14:16,ink);
        int key=w>=422 ? 174:w/2-16;
        ui_round(g,left+w-16-key,y+10,key,32,t->radius,active?t->on_accent:t->surface);
        shell_button(g,left+w-12-key,y+16,key-8,bindings.map[id].text,w>=422 ? 14:13,active?t->accent:t->muted);
    }
    const char *foot[]={TR("Previous","上一页"),TR("Close","关闭"),TR("Next","下一页")};
    for(int j=0;j<3;j++) {
        int x=left+j*w/3,y=top+rows*52;
        panel_action(g,x+5,y+3,w/3-10,foot[j],guide_over==GUIDE_FOOT+j);
    }
}

static int shortcut_key(unsigned code,unsigned mods) {
    if(!p17_enabled() || shell_blocked()) return 0;
    if(code==29 || code==97 || code==42 || code==54 || code==56 || code==100 ||
       code==125 || code==126) return 0;
    unsigned key=mods*256+code;
    for(int i=1;i<P17_ACTION_LIMIT;i++) if(bindings.map[i].key==key) {
        p17_action(i);
        return 1;
    }
    if(mods==12 && code==21) { tools_show(TOOL_SESSION); return 1; }
    if(mods==12 && code==25) { tools_show(TOOL_PLUGINS); return 1; }
    if(help_open && mods==12 && code==22) { tools_show(TOOL_MENU); return 1; }
    if(help_open) {
        guide_over=-1;
        if(code==1) help_open=0;
        else if(code==28 || code==96) p17_action(guide[help_row]);
        else if(code==104 || code==105) guide_page(-1);
        else if(code==109 || code==106) guide_page(1);
        else if(code==103 || code==108 || code==15)
            help_row=(help_row+GUIDE_COUNT+((code==103 || (code==15 && (mods&1))) ? -1:1))%GUIDE_COUNT;
        redraw=1;
        return 1;
    }
    /* Older switch/launcher handlers use subset tests. Suppress those
     * handlers even with extra modifiers once P17 owns a chord. Ctrl+Space
     * remains the editor IME toggle. Alt+P follows the factory launcher. */
    if(mods&8) {
        if(code==25 && mods==8 && bindings.map[P17_LAUNCHER].key==8*256+57)
            p17_action(P17_LAUNCHER);
        if(code==25 || code==57 || code==24 || code==46 || code==49 ||
           code==62 || code==15 || code==20 || ((mods&4) && code==37)) return 1;
    }
    return 0;
}
#undef GUIDE_COUNT
#undef TR
