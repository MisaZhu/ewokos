/* Disposable QEMU image only. Use public desktop operations as the session
 * user. A real workspace switch acknowledges each screenshot from QMP. */
#include "../desktop-client.h"
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <sys/wait.h>

static desktop_state_t s;
#define CHECK(x) do { if(!(x)) { klog("P16_FAIL line=%d errno=%d\n",__LINE__,errno); return 1; } } while(0)
#define WAIT(x) do { uint64_t end=kernel_tic_ms(0)+30000; do { \
    usleep(50000); CHECK(kernel_tic_ms(0)<end); \
} while(!(x)); } while(0)

static int spawn(const char *cmd,int cli) {
    int pid=fork();
    if(!pid) {
        if(cli) {
            int fd=open("/home/misa/qa-ctl",O_CREAT|O_WRONLY|O_TRUNC,0600);
            if(fd<0 || dup2(fd,1)<0) _exit(125);
            if(fd!=1) close(fd);
        }
        proc_exec(cmd);
        _exit(127);
    }
    if(!cli) return pid;
    int status=-1;
    return pid>0 && waitpid(pid,&status,0)==pid && !status;
}

static int config(const char *text) {
    int fd=open("/home/misa/.config/ewdesktop/theme.json",O_CREAT|O_TRUNC|O_WRONLY,0600);
    if(fd<0) return 0;
    int n=strlen(text);
    int ok=write(fd,text,n)==n;
    return close(fd)==0 && ok;
}

static int snapshot(const char *name,unsigned id,unsigned preview) {
    ew_theme_t t;
    CHECK(desktop_exchange(DESK_THEME_INFO,0,NULL,&t,sizeof(t))==1);
    CHECK(t.id==id && t.preview==preview);
    CHECK(desktop_call(DESK_LIST,0,&s)==1 && s.focused==EW_APP_editor &&
          s.windows[EW_APP_notes-1]==1 && s.windows[EW_APP_files-1]==1 &&
          s.windows[EW_APP_terminal-1]==1 && s.windows[EW_APP_editor-1]==1);
    klog("P16_SHOT %s id=%u preview=%u bg=%x term=%x editor=%x accent=%x focus=%x selection=%x\n",
         name,id,preview,t.bg,t.terminal_bg,t.editor_bg,t.accent,t.focus,t.selection);
    WAIT(desktop_call(DESK_LIST,0,&s)==1 && s.workspace==1);
    CHECK(desktop_action(DESK_SWITCH,1)==1);
    WAIT(desktop_call(DESK_LIST,0,&s)==1 && !s.workspace && s.focused==EW_APP_editor);
    return 0;
}

int main(void) {
    session_info_t user;
    CHECK(!session_get_by_name("misa",&user) && user.uid>1 && user.gid>1 &&
          !setgid(user.gid) && !setuid(user.uid) && !setenv("HOME",user.home) &&
          !setenv("USER","misa") && !setenv("NSH_LANG","zh") &&
          !setenv("WAYLAND_DISPLAY","/tmp/wayland-0"));
    int restart=!access("/home/misa/qa-ctl",F_OK);
    if(!restart) {
        mkdir("/home/misa/.config",0700);
        mkdir("/home/misa/.config/ewdesktop",0700);
        CHECK(config("{bad json"));
    }
    CHECK(spawn("/apps/ewwayd/ewwayd native",0)>0);
    module_info_t m;
    WAIT(desktop_exchange(DESK_MODULES,0,NULL,&m,sizeof(m))==1 && m.active==255);
    ew_theme_t t;
    CHECK(desktop_exchange(DESK_THEME_INFO,0,NULL,&t,sizeof(t))==1 && !t.preview);
    if(restart) {
        CHECK(t.id==EW_ENDOR && t.accent==0xff226644);
        klog("P16_RESTART_OK\n");
        for(;;) usleep(500000);
    }
    unsigned baseline=!access("/etc/wayland-p17",F_OK)?EW_FOREST:EW_DEFAULT;
    CHECK(t.id==baseline);
    CHECK(desktop_action(DESK_LAYOUT,3)==1);
    static const unsigned apps[]={EW_APP_notes,EW_APP_files,EW_APP_terminal,EW_APP_editor};
    for(unsigned i=0;i<sizeof(apps)/sizeof(*apps);i++) {
        CHECK(desktop_action(DESK_LAUNCH,apps[i])==1);
        WAIT(desktop_call(DESK_LIST,0,&s)==1 && s.focused==apps[i] && s.windows[apps[i]-1]==1);
    }
    CHECK(!snapshot("fallback",baseline,0));
    CHECK(spawn("/bin/ewctl theme preview dark",1));
    CHECK(!snapshot("preview",EW_DARK,1));
    CHECK(spawn("/bin/ewctl theme cancel",1));
    CHECK(!snapshot("cancel",baseline,0));
    CHECK(spawn("/bin/ewctl theme apply contrast",1));
    CHECK(!snapshot("contrast",EW_CONTRAST,0));
    CHECK(config("{bad json"));
    CHECK(desktop_action(DESK_THEME_RELOAD,0)==0);
    CHECK(!snapshot("invalid",EW_CONTRAST,0));
    CHECK(spawn("/bin/ewctl theme apply endor",1));
    CHECK(!snapshot("endor",EW_ENDOR,0));
    CHECK(config("{\"theme\":\"endor\",\"accent\":\"#226644\"}"));
    CHECK(spawn("/bin/ewctl theme reload",1));
    CHECK(!snapshot("override",EW_ENDOR,0));
    CHECK(spawn("/bin/ewctl module all off",1));
    WAIT(desktop_exchange(DESK_MODULES,0,NULL,&m,sizeof(m))==1 && !m.active);
    CHECK(!snapshot("native",EW_ENDOR,0));
    klog("P16_DONE\n");
    for(;;) usleep(500000);
}
