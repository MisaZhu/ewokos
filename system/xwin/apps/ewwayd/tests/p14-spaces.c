/* QEMU private-image wlsession. Never installed on the published image. */
#include "../desktop-client.h"
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <sys/wait.h>
#include <stdio.h>
#include <stdlib.h>

#define CHECK(test) do { if(!(test)) { klog("P14_FAIL line=%d errno=%d\n",__LINE__,errno); return 1; } } while(0)
static const char output[]="/home/misa/p14-test-stdout";

static int cli(const char *args,const char *expected) {
    char cmd[96];
    snprintf(cmd,sizeof(cmd),"/bin/ewctl %s",args);
    int pid=fork();
    if(pid<0) return 0;
    if(!pid) {
        int fd=open(output,O_CREAT|O_WRONLY|O_TRUNC,0600);
        if(fd<0 || dup2(fd,1)<0) _exit(125);
        if(fd!=1) close(fd);
        proc_exec(cmd);
        _exit(127);
    }
    int status=-1,got;
    uint64_t end=kernel_tic_ms(0)+6000;
    while(!(got=waitpid(pid,&status,WNOHANG))) {
        if(kernel_tic_ms(0)>=end) return 0;
        usleep(30000);
    }
    if(got!=pid) return 0;
    int fd=open(output,O_RDONLY);
    if(fd<0) return 0;
    char data[2048]={0};
    int n=read(fd,data,sizeof(data)-1);
    close(fd);
    if(n<=0 || !strstr(data,expected)) return 0;
    return !strcmp(expected,"rejected") ? status!=0:status==0;
}

static int read_spaces(space_prefs_t *s) {
    return desktop_exchange(DESK_SPACES_INFO,0,NULL,s,sizeof(*s))==1;
}

int main(void) {
    session_info_t user;
    CHECK(!session_get_by_name("misa",&user) && user.uid>1 && user.gid>1 &&
          !setgid(user.gid) && !setuid(user.uid) && getuid()==(uid_t)user.uid &&
          getgid()==(gid_t)user.gid && !setenv("HOME",user.home) &&
          !setenv("USER","misa") && !setenv("WAYLAND_DISPLAY","/tmp/wayland-0"));
    int restart=!access(output,F_OK);
    int server=fork();
    if(!server) { proc_exec("/apps/ewwayd/ewwayd native"); _exit(127); }
    CHECK(server>0);
    uint64_t end=kernel_tic_ms(0)+30000;
    space_prefs_t prefs;
    while(!read_spaces(&prefs)) {
        CHECK(kernel_tic_ms(0)<end);
        usleep(100000);
    }
    if(!restart) {
        CHECK(prefs.count==4 && !prefs.mode[0] && prefs.mode[1]==3 &&
              prefs.mode[2]==1 && prefs.mode[3]==2);
        CHECK(cli("spaces 10","accepted"));
        CHECK(cli("workspace 10","accepted"));
        CHECK(cli("layout smart","accepted"));
        CHECK(cli("rename 10 Studio","accepted"));
        CHECK(cli("assign notes 10","accepted"));
        CHECK(cli("assign desktop 1","rejected"));
        CHECK(cli("workspace 1","accepted"));
        CHECK(cli("layout","workspace=10 layout=smart ratio=500 name=Studio"));
        CHECK(cli("launch notes","accepted"));
        desktop_state_t s;
        end=kernel_tic_ms(0)+20000;
        do {
            usleep(120000);
            CHECK(kernel_tic_ms(0)<end && desktop_call(DESK_LIST,0,&s)==1);
        } while(s.focused!=EW_APP_notes);
        CHECK(s.workspace==9 && cli("spaces 9","rejected"));
        CHECK(cli("move 1","accepted"));
        CHECK(desktop_call(DESK_LIST,0,&s)==1 && s.workspace==0 && s.focused==EW_APP_notes);
        klog("P14_UI_READY\n");
    } else {
        CHECK(prefs.count==10 && prefs.mode[0]==1 && prefs.mode[1]==3 &&
              prefs.mode[9]==3 && prefs.home[EW_APP_notes-1]==10);
        CHECK(!strcmp(prefs.names[9],"Studio") && cli("layout","org.ewokos.notes workspace=10"));
        CHECK(cli("spaces 1","accepted"));
        CHECK(read_spaces(&prefs) && prefs.count==1 && !prefs.home[EW_APP_notes-1] &&
              !prefs.names[9][0]);
        CHECK(cli("workspace 2","rejected"));
        klog("P14_RESTART_OK\n");
    }
    for(;;) usleep(500000);
}
