/* QEMU-only wlsession replacement for a disposable copy of a P12 rootfs. */
#include "../desktop-client.h"
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <ewoksys/syscall.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>

static desktop_client_t watch[4];
static desktop_state_t s;
#define CHECK(test) do { if(!(test)) { \
    klog("P13_FAIL line=%d errno=%d revision=%u focus=%u running=%x starting=%x\n", \
         __LINE__,errno,s.revision,s.focused,s.running,s.starting); return 1; } } while(0)
#define WAIT_FOR(condition) do { \
    uint64_t deadline=kernel_tic_ms(0)+30000; \
    while(!(condition)) { \
        CHECK(kernel_tic_ms(0)<deadline && desktop_poll(watch,&s)>=0); \
        usleep(30000); \
    } \
} while(0)
#define BIT(app) (1u<<((app)-1))

static int spawn(const char *cmd) {
    int pid=fork();
    if(!pid) {
        for(int i=0;i<4;i++) desktop_close(&watch[i]);
        /* wlsession has no interactive console. Collect CLI stdout in the
         * private guest and leave the compositor's descriptors unchanged. */
        if(!strncmp(cmd,"/bin/ewctl ",11)) {
            int fd=open("/home/misa/qa-ctl", O_CREAT|O_WRONLY|O_TRUNC,0600);
            if(fd<0 || dup2(fd,1)<0) _exit(125);
            if(fd!=1) close(fd);
        }
        proc_exec(cmd);
        _exit(127);
    }
    return pid;
}

static int success(int pid) {
    int status=-1;
    uint64_t until=kernel_tic_ms(0)+5000;
    while(pid>0 && kernel_tic_ms(0)<until) {
        int result=waitpid(pid,&status,WNOHANG);
        if(result) {
            klog("P13_CLI pid=%d status=%d result=%d\n",pid,status,result);
            return result==pid && status==0;
        }
        usleep(30000);
    }
    procinfo_t p;
    if(!proc_info(pid,&p))
        klog("P13_TIMEOUT pid=%d cmd=%s state=%d wait=%d\n",pid,p.cmd,p.state,p.wait_for);
    return 0;
}

/* Select only the launched panel in this isolated guest. Confirm UUID
 * immediately before injecting a crash so a recycled PID cannot match. */
static int stop_panel(void) {
    static const char panel[]="/apps/nsh/wlnsh --p11 desktop";
    int count=syscall0(SYS_GET_PROCS_NUM)+32;
    if(count<=32 || count>16384) return 0;
    procinfo_t *ps=calloc(count,sizeof(*ps));
    if(!ps) return 0;
    int n=syscall2(SYS_GET_PROCS,count,(ewokos_addr_t)ps),ok=0;
    for(int i=0;i<n && i<count;i++) {
        procinfo_t *p=ps+i;
        if(p->type!=TASK_TYPE_PROC || p->uid!=(int)getuid() || p->pid<=1 ||
           p->state==UNUSED || p->state==ZOMBIE || !p->uuid ||
           strncmp(p->cmd,panel,sizeof(panel)-1) ||
           p->cmd[sizeof(panel)-1+strspn(p->cmd+sizeof(panel)-1," ")]) continue;
        if(proc_get_uuid(p->pid)==p->uuid) ok=!kill(p->pid,SIGKILL);
        break;
    }
    free(ps);
    return ok;
}

int main(void) {
    enum { counter=EW_APP_counter, terminal=EW_APP_terminal, panel=EW_APP_desktop };
    session_info_t user;
    CHECK(!session_get_by_name("misa",&user) && user.uid>1 && user.gid>1 &&
          !setgid(user.gid) && !setuid(user.uid) && getuid()==(uid_t)user.uid &&
          getgid()==(gid_t)user.gid && !setenv("HOME",user.home) &&
          !setenv("USER","misa") && !setenv("WAYLAND_DISPLAY","/tmp/wayland-0"));
    CHECK(desktop_call(DESK_LIST,0,&s)<0);
    int server=spawn("/apps/ewwayd/ewwayd native");
    CHECK(server>0);
    klog("P13_SERVER_STARTED\n");
    uint64_t until=kernel_tic_ms(0)+30000;
    while(desktop_call(DESK_LIST,0,&s)!=1) {
        CHECK(kernel_tic_ms(0)<until);
        usleep(100000);
    }
    CHECK(s.revision && (s.available&BIT(panel)) && (s.available&BIT(counter)));
    klog("P13_SNAPSHOT_OK\n");
    CHECK(success(spawn("/bin/ewctl list")));
    static char output[4096];
    int fd=open("/home/misa/qa-ctl",O_RDONLY);
    CHECK(fd>=0 && read(fd,output,sizeof(output)-1)>0);
    close(fd);
    CHECK(strstr(output,"EWCTL revision=") && strstr(output,"org.ewokos.counter pinned=") &&
          strstr(output,"org.ewokos.terminal pinned=") && strstr(output,"\ndock "));
    klog("P13_LIST_OK\n");
    CHECK(!desktop_action(DESK_LAUNCH,DESK_APPS+1));
    CHECK(!desktop_action(999,counter));
    CHECK(!desktop_action(DESK_NEW_WINDOW,counter));
    CHECK(!desktop_action(DESK_FOCUS,counter));
    CHECK(!desktop_action(DESK_PIN,panel));
    klog("P13_REJECT_OK\n");
    for(unsigned i=0;i<4;i++) {
        until=kernel_tic_ms(0)+3000;
        int rc;
        do {
            usleep(30000);
            rc=desktop_poll(&watch[i],&s);
        } while(!rc && kernel_tic_ms(0)<until);
        CHECK(rc==1 && s.revision);
    }
    klog("P13_WATCH_OK\n");
    CHECK(desktop_call(DESK_WATCH,0,&s)==0);
    for(int i=1;i<4;i++) desktop_close(&watch[i]);
    klog("P13_LIMIT_OK\n");
    CHECK(success(spawn("/bin/ewctl pin terminal")));
    WAIT_FOR(s.pinned&BIT(terminal));
    CHECK(success(spawn("/bin/ewctl unpin org.ewokos.terminal")));
    WAIT_FOR(!(s.pinned&BIT(terminal)));
    desktop_close(watch);
    s.revision=0;
    WAIT_FOR(s.revision);
    CHECK(!(s.pinned&BIT(terminal)));
    klog("P13_IPC_OK\n");

    int client=spawn("/bin/ewctl launch counter");
    CHECK(desktop_action(DESK_LAUNCH,counter)==1);
    CHECK(success(client));
    WAIT_FOR(s.windows[counter-1]==1 && s.focused==counter);
    CHECK(s.recent[0]==counter && !(s.starting&BIT(counter)));
    klog("P13_COUNTER_READY\n");
    /* The host clicks +1 and opens Desktop from the native top bar. */
    WAIT_FOR(s.windows[panel-1]==1 && s.focused==panel);
    CHECK(success(spawn("/bin/ewctl focus counter")));
    WAIT_FOR(s.focused==counter);
    for(int i=0;i<3;i++) {
        usleep(300000);
        CHECK(stop_panel());
        WAIT_FOR(!s.windows[panel-1]);
        if(i<2) WAIT_FOR(s.windows[panel-1]==1);
        CHECK(s.focused==counter && s.windows[counter-1]==1);
    }
    WAIT_FOR(!(s.available&BIT(panel)));
    CHECK(!desktop_action(DESK_LAUNCH,panel));
    klog("P13_RECOVERY_OK\n");
    /* The host checks pixels before switching workspace with Alt+2. */
    WAIT_FOR(s.workspace==1);
    CHECK(success(spawn("/bin/ewctl launch terminal")));
    WAIT_FOR(s.windows[terminal-1]==1);
    CHECK(success(spawn("/bin/ewctl new-window terminal")));
    WAIT_FOR(s.windows[terminal-1]==2);
    CHECK(desktop_action(DESK_LAUNCH,terminal)==1);
    CHECK(desktop_call(DESK_LIST,0,&s)==1 && s.windows[terminal-1]==2 &&
          !(s.starting&BIT(terminal)) && s.windows[counter-1]==1);
    klog("P13_TERMINALS_OK\n");
    WAIT_FOR(!s.revision);
    desktop_state_t hidden={0};
    CHECK(!memcmp(&s,&hidden,sizeof(s)));
    CHECK(desktop_call(DESK_LIST,0,&s)==1 && !memcmp(&s,&hidden,sizeof(s)));
    CHECK(!desktop_action(DESK_LAUNCH,counter) && !desktop_action(DESK_UNPIN,counter));
    CHECK(proc_get_uuid(server));
    klog("P13_PASS\n");
    desktop_close(watch);
    for(;;) usleep(1000000);
}
