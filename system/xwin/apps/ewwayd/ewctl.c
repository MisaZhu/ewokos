#include "desktop-client.h"
#include "shortcuts.h"
#include <stdio.h>

#define ENTRY(key,...) [EW_APP_##key]=EW_APP_ID(key),
static const char *const ids[DESK_APPS+1]={ EW_APPS(ENTRY) };
#undef ENTRY
#define VERB(name,code,verb) {verb,DESK_##name},
static const struct { const char *name; unsigned op; } verbs[]={ DESK_ACTIONS(VERB) };
#undef VERB

static void print_order(const char *label,const unsigned *items,unsigned n) {
    printf("%s",label);
    for(unsigned i=0;i<n;i++) if(items[i] && items[i]<=DESK_APPS)
        printf(" %s",ids[items[i]]);
    printf("\n");
}

static void show(const desktop_state_t *s) {
    if(!s->revision) {
        printf("EWCTL unavailable\n");
        return;
    }
    printf("EWCTL revision=%u workspace=%u dark=%u dpi=%u\n",
           s->revision,s->workspace+1,s->dark,s->dpi);
    for(unsigned i=0;i<DESK_APPS;i++) {
        unsigned mask=1u<<i;
        if(!(s->available&mask)) continue;
        printf("%s pinned=%u running=%u starting=%u windows=%u focused=%u\n",
               ids[i+1],!!(s->pinned&mask),!!(s->running&mask),
               !!(s->starting&mask),s->windows[i],s->focused==i+1);
    }
    print_order("dock",s->dock,DESK_APPS);
    print_order("recent",s->recent,DESK_RECENTS);
}

static const char *const modes[]={"floating","tile","scroll","smart"};
static const char *const dirs[]={"left","up","right","down"};

static int read_spaces(void) {
    space_prefs_t prefs;
    if(desktop_exchange(DESK_SPACES_INFO,0,NULL,&prefs,sizeof(prefs))!=1 ||
       !prefs.count || prefs.count>SPACE_COUNT) {
        printf("EWCTL unavailable\n");
        return 1;
    }
    printf("EWCTL spaces=%u\n",prefs.count);
    for(unsigned i=0;i<prefs.count;i++) {
        if(prefs.mode[i]>3) return 1;
        prefs.names[i][SPACE_NAME-1]=0;
        printf("workspace=%u layout=%s ratio=%u name=%s\n",i+1,modes[prefs.mode[i]],
               prefs.ratio[i] ? prefs.ratio[i]:500,prefs.names[i]);
    }
    for(unsigned i=0;i<DESK_APPS;i++)
        if(prefs.home[i]) printf("%s workspace=%u\n",ids[i+1],prefs.home[i]);
    return 0;
}

static unsigned app_id(const char *s) {
    for(unsigned i=1;i<=DESK_APPS;i++)
        if(!strcmp(s,ids[i]) || !strcmp(s,strrchr(ids[i],'.')+1)) return i;
    return 0;
}

static int number(const char *s) {
    if(!strcmp(s,"10")) return 10;
    return s[0]>='0' && s[0]<='9' && !s[1] ? s[0]-'0':-1;
}

static int space_command(int argc,char **argv) {
    if(argc<2) return 2;
    const char *verb=argv[1],*name=NULL;
    int op=0,arg=-1;
    if(argc==2 && !strcmp(verb,"layout")) return read_spaces();
    if(argc==2 && !strcmp(verb,"float")) { op=DESK_FLOAT; arg=0; }
    if(argc==3) {
        const char *v=argv[2];
        if(!strcmp(verb,"workspace")) op=DESK_SWITCH;
        if(!strcmp(verb,"spaces")) op=DESK_SPACES;
        if(!strcmp(verb,"move")) op=DESK_MOVE;
        if(op) {
            arg=number(v);
            if(arg<=0) return 2;
        }
        if(!strcmp(verb,"step")) {
            op=DESK_STEP;
            if(!strcmp(v,"prev")) arg=0;
            if(!strcmp(v,"next")) arg=1;
        }
        if(!strcmp(verb,"layout")) op=DESK_LAYOUT;
        if(!strcmp(verb,"swap")) op=DESK_SWAP;
        if(!strcmp(verb,"direction")) op=DESK_DIRECTION;
        if(op==DESK_LAYOUT || op==DESK_SWAP || op==DESK_DIRECTION)
            for(int i=0;i<4;i++) if(!strcmp(v,op==DESK_LAYOUT ? modes[i]:dirs[i])) arg=i;
    }
    if(argc==4 && !strcmp(verb,"assign")) {
        int id=app_id(argv[2]),home=number(argv[3]);
        if(!id || home<0) return 2;
        op=DESK_ASSIGN;
        arg=(id<<8)|home;
    }
    if(argc==4 && !strcmp(verb,"rename")) {
        op=DESK_RENAME;
        arg=number(argv[2]);
        name=argv[3];
        if(arg<=0 || strlen(name)>=SPACE_NAME) return 2;
    }
    if(!op || arg<0) return 2;
    int rc=desktop_exchange(op,arg,name,NULL,0);
    printf("EWCTL %s %s\n",verb,rc<0 ? "no-reply":rc ? "accepted":"rejected");
    return rc==1 ? 0:1;
}

static int modules(int argc,char **argv) {
    static const char *const names[]={
        "bar","dock","spaces","launcher","overview","control","notices","osd"
    };
    if(argc==2 && !strcmp(argv[1],"modules")) {
        module_info_t info;
        if(desktop_exchange(DESK_MODULES,0,NULL,&info,sizeof(info))!=1) {
            printf("EWCTL modules unavailable\n");
            return 1;
        }
        printf("EWCTL modules requested=%u active=%u\n",info.requested,info.active);
        for(unsigned i=0;i<8;i++)
            printf("%s %s\n",names[i],info.active&(1u<<i) ? "resident":
                   info.requested&(1u<<i) ? "fallback":"native");
        return 0;
    }
    if(argc==4 && !strcmp(argv[1],"module")) {
        unsigned mask=!strcmp(argv[2],"all") ? 255:0;
        for(unsigned i=0;i<8;i++) if(!strcmp(argv[2],names[i])) mask=1u<<i;
        int on=!strcmp(argv[3],"on");
        if(!mask || (!on && strcmp(argv[3],"off"))) return 2;
        int rc=desktop_action(DESK_MODULE,mask|(on<<8));
        printf("EWCTL module %s %s %s\n",argv[2],argv[3],rc==1 ? "accepted":"rejected");
        return rc==1 ? 0:1;
    }
    return 2;
}

static int theme_command(int argc,char **argv) {
    static const char *const names[]=EW_THEME_NAMES;
    if(argc<2 || strcmp(argv[1],"theme")) return 2;
    if(argc==2) {
        ew_theme_t t;
        if(desktop_exchange(DESK_THEME_INFO,0,NULL,&t,sizeof(t))!=1 || t.id>=EW_THEME_COUNT) {
            printf("EWCTL theme unavailable\n");
            return 1;
        }
        printf("EWCTL theme=%s preview=%u dark=%u bg=%x ink=%x accent=%x font=%u icons=%u wallpaper=%u\n",
               names[t.id],t.preview,t.dark,t.bg,t.ink,t.accent,t.font,t.icons,t.wallpaper);
        return 0;
    }
    unsigned op=0,id=0;
    if(argc==3) {
        if(!strcmp(argv[2],"cancel")) op=DESK_THEME_CANCEL;
        if(!strcmp(argv[2],"reload")) op=DESK_THEME_RELOAD;
    } else if(argc==4) {
        if(!strcmp(argv[2],"preview")) op=DESK_THEME_PREVIEW;
        if(!strcmp(argv[2],"apply")) op=DESK_THEME_APPLY;
        while(id<EW_THEME_COUNT && strcmp(argv[3],names[id])) id++;
    }
    if(!op || id==EW_THEME_COUNT) return 2;
    int ok=desktop_action(op,id)==1;
    printf("EWCTL theme %s %s\n",argv[2],ok ? "accepted":"rejected");
    return ok ? 0:1;
}

int main(int argc,char **argv) {
    if(argc==2 && !strcmp(argv[1],"keys")) {
        keymap_t keys;
        if(desktop_exchange(DESK_KEYS,0,NULL,&keys,sizeof(keys))!=1) return 1;
        for(int i=1;i<P17_ACTION_LIMIT;i++) {
            keys.map[i].text[CHORD_MAX-1]=0;
            printf("%s %s\n",shortcuts[i].name,keys.map[i].text);
        }
        return 0;
    }
    if(argc==3 && !strcmp(argv[1],"action")) {
        int id=shortcut_id(argv[2]);
        int ok=id && desktop_action(DESK_ACTION,id)==1;
        printf("EWCTL action %s %s\n",argv[2],ok ? "accepted":"rejected");
        return ok ? 0:1;
    }
    int theme=theme_command(argc,argv);
    if(theme!=2) return theme;
    int module=modules(argc,argv);
    if(module!=2) return module;
    desktop_state_t s;
    if(argc==2 && !strcmp(argv[1],"list")) {
        if(desktop_call(DESK_LIST,0,&s)!=1) {
            printf("EWCTL no desktop reply\n");
            return 1;
        }
        show(&s);
        return s.revision ? 0:1;
    }
    if(argc==2 && !strcmp(argv[1],"watch")) {
        static desktop_client_t client;
        int disconnected=0;
        for(;;) {
            int rc=desktop_poll(&client,&s);
            if(rc>0) { show(&s); disconnected=0; }
            if(rc<0 && !disconnected) {
                printf("EWCTL disconnected, retrying\n");
                disconnected=1;
            }
            usleep(rc<0 ? 500000:50000);
        }
    }
    if(argc==3) {
        for(unsigned v=0;v<sizeof(verbs)/sizeof(*verbs);v++) {
            if(strcmp(argv[1],verbs[v].name)) continue;
            unsigned id=app_id(argv[2]);
            if(id) {
                int rc=desktop_action(verbs[v].op,id);
                printf("EWCTL %s %s %s\n",verbs[v].name,ids[id],
                       rc<0 ? "no-reply":rc ? "accepted":"rejected");
                return rc==1 ? 0:1;
            }
        }
    }
    int result=space_command(argc,argv);
    if(result!=2) return result;
    printf("usage: ewctl list | watch | {launch|focus|new-window|pin|unpin} APP\n"
           "       ewctl keys | action NAME (reload reads keyboard.json)\n"
           "       ewctl theme [preview|apply default|endor|dark|contrast|forest|tokyo|mocha|gruvbox|nord|custom] | theme cancel|reload\n"
           "       ewctl modules | module {bar|dock|spaces|launcher|overview|control|notices|osd|all} on|off\n"
           "       ewctl layout [floating|tile|scroll|smart] | float | step next|prev\n"
           "       ewctl {workspace|move|spaces} N | {swap|direction} left|up|right|down\n"
           "       ewctl rename N NAME | assign APP N (0 clears assignment)\n");
    return 2;
}
