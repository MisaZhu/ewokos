/* QEMU-only wlsession replacement for a disposable copy of a P15 rootfs. */
#include "../desktop-client.h"
#include "../shortcuts.h"
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <ewoksys/syscall.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/wait.h>

#include "../resident-client.h"
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_buffer.h>
static desktop_client_t watch;
static desktop_state_t s;
#define CHECK(test) do { if(!(test)) { \
    klog("P15_FAIL line=%d errno=%d revision=%u focus=%u running=%x starting=%x\n", \
         __LINE__,errno,s.revision,s.focused,s.running,s.starting); return 1; } } while(0)
#define WAIT_FOR(condition) do { \
    uint64_t deadline=kernel_tic_ms(0)+30000; \
    while(!(condition)) { \
        CHECK(kernel_tic_ms(0)<deadline && desktop_poll(&watch,&s)>=0); \
        usleep(30000); \
    } \
} while(0)
#define BIT(app) (1u<<((app)-1))

static int spawn(const char *cmd) {
    int pid=fork();
    if(!pid) {
        desktop_close(&watch);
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
            klog("P15_CLI pid=%d status=%d result=%d\n",pid,status,result);
            return result==pid && status==0;
        }
        usleep(30000);
    }
    procinfo_t p;
    if(!proc_info(pid,&p))
        klog("P15_TIMEOUT pid=%d cmd=%s state=%d wait=%d\n",pid,p.cmd,p.state,p.wait_for);
    return 0;
}

static int keys_blocked(void) {
    keymap_t keys;
    return desktop_exchange(DESK_KEYS,0,NULL,&keys,sizeof(keys))==0 &&
           desktop_action(DESK_ACTION,P17_HELP)==0 &&
           desktop_action(DESK_ACTION,P17_TERMINAL)==0;
}

static int theme_blocked(void) {
    ew_theme_t t;
    return desktop_exchange(DESK_THEME_INFO,0,NULL,&t,sizeof(t))==0 &&
           desktop_action(DESK_THEME_PREVIEW,EW_CONTRAST)==0 &&
           desktop_action(DESK_THEME_APPLY,EW_ENDOR)==0 &&
           desktop_action(DESK_THEME_RELOAD,0)==0 &&
           desktop_action(DESK_THEME_CANCEL,0)==0;
}

static int server;
static int modules(unsigned active) {
    module_info_t m;
    uint64_t until=kernel_tic_ms(0)+15000;
    do {
        if(desktop_exchange(DESK_MODULES,0,NULL,&m,sizeof(m))==1 &&
           m.active==active) return 1;
        usleep(50000);
    } while(kernel_tic_ms(0)<until);
    return 0;
}

static int worker(procinfo_t *out) {
    static const char name[]="/apps/nsh/wlnsh --resident ";
    int cap=syscall0(SYS_GET_PROCS_NUM)+16;
    if(cap<16 || cap>16384) return -1;
    procinfo_t *list=calloc(cap,sizeof(*list));
    if(!list) return -1;
    int n=syscall2(SYS_GET_PROCS,cap,(ewokos_addr_t)list),count=0;
    for(int i=0;i<n && i<cap;i++) {
        procinfo_t *p=&list[i];
        if(p->type!=TASK_TYPE_PROC || p->uid!=(int)getuid() || p->father_pid!=server ||
           p->state==UNUSED || p->state==ZOMBIE || !p->uuid ||
           strncmp(p->cmd,name,sizeof(name)-1)) continue;
        *out=*p;
        count++;
    }
    free(list);
    return count;
}

/* The compositor must return the loan with no snapshot even when the
 * caller knows the service name, command ID and exact size of the buffer. */
static int rejected(void) {
    procinfo_t p;
    if(worker(&p)!=1) return 0;
    char name[IPC_NAME_MAX];
    const char *start=strstr(p.cmd,"ews.");
    if(!start) return 0;
    size_t n=strcspn(start," ");
    if(n>=sizeof(name)) return 0;
    memcpy(name,start,n); name[n]=0;
    ipc_conn_t conn;
    ipc_buffer_t b;
    if(ipc_connect(name,&conn) || ipc_buffer_alloc(sizeof(resident_page_t),&b)) return 0;
    memset(b.addr,0,b.size);
    ewokos_addr_t result=1;
    uint64_t now;
    kernel_tic(NULL,&now);
    int rc=ipc_lend_mut(conn,RS_MAGIC,b.handle,now+5000000,&result);
    int ok=!rc && !result && !((resident_page_t*)b.addr)->state.epoch;
    ipc_buffer_free(b.handle);
    ipc_disconnect(conn);
    return ok;
}

/* --stall replaces wlnsh in the disposable guest only. The worker
 * authenticates normally and takes its first snapshot but never submits. */
static int stall(const resident_state_t *state,resident_frame_t *frame) {
    (void)frame;
    klog("P15_STALL epoch=%u\n",state->epoch);
    for(;;) usleep(500000);
    return 1;
}

/* Called by the disposable QEMU session. Transitions are synchronized to
 * actual launches from the Python harness, not timers or synthetic state. */
static int mixed(void) {
    CHECK(success(spawn("/bin/ewctl module bar off")) && modules(RS_ALL^RS_BAR));
    klog("P15_MIXED native-bar\n");
    WAIT_FOR(s.focused==EW_APP_calc);
    CHECK(success(spawn("/bin/ewctl module launcher off")));
    CHECK(success(spawn("/bin/ewctl module bar on")) && modules(RS_ALL^RS_LAUNCHER));
    klog("P15_MIXED native-menu\n");
    WAIT_FOR(s.focused==EW_APP_notes);
    CHECK(success(spawn("/bin/ewctl launch desktop")));
    WAIT_FOR(s.focused==EW_APP_calc);
    CHECK(success(spawn("/bin/ewctl module launcher on")) && modules(RS_ALL));
    CHECK(success(spawn("/bin/ewctl launch desktop")));
    WAIT_FOR(s.focused==EW_APP_notes);
    CHECK(!s.windows[EW_APP_desktop-1] && s.windows[EW_APP_calc-1]==1 &&
          s.windows[EW_APP_notes-1]==1 && proc_get_uuid(server));
    klog("P15_MIXED pass\n");
    for(;;) usleep(500000);
}

int main(int argc,char **argv) {
    if(argc>1 && !strcmp(argv[1],"--resident")) return resident_client(argc,argv,stall);

    session_info_t user;
    CHECK(!session_get_by_name("misa",&user) && user.uid>1 && user.gid>1 &&
          !setgid(user.gid) && !setuid(user.uid) && getuid()==(uid_t)user.uid &&
          getgid()==(gid_t)user.gid && !setenv("HOME",user.home) &&
          !setenv("USER","misa") && !setenv("WAYLAND_DISPLAY","/tmp/wayland-0"));
    server=spawn("/apps/ewwayd/ewwayd native");
    CHECK(server>0 && modules(RS_ALL));
    if(!access("/etc/wayland-p15-mixed",F_OK)) return mixed();
    klog("P15_IDLE_START\n");
    usleep(3800000);
    klog("P15_IDLE_END\n");
    CHECK(rejected());
    CHECK(success(spawn("/bin/ewctl modules")));
    if(!access("/etc/wayland-p17",F_OK)) {
        keymap_t keys;
        CHECK(desktop_exchange(DESK_KEYS,0,NULL,&keys,sizeof(keys))==1 &&
              keys.map[P17_TERMINAL].key==chord("Alt+Enter"));
        CHECK(success(spawn("/bin/ewctl keys")));
        CHECK(success(spawn("/bin/ewctl action reload")));
        CHECK(!desktop_action(DESK_ACTION,P17_ACTION_LIMIT));
        klog("P17_CLI_OK\n");
    }
    CHECK(!desktop_action(DESK_MODULE,3));
    CHECK(success(spawn("/bin/ewctl module dock off")));
    CHECK(modules(RS_ALL^RS_DOCK));
    CHECK(success(spawn("/bin/ewctl module dock on")) && modules(RS_ALL));
    for(int m=1;m<=RS_OSD;m*=2) {
        CHECK(desktop_action(DESK_MODULE,m)==1 && modules(RS_ALL^m));
        CHECK(desktop_action(DESK_MODULE,256|m)==1 && modules(RS_ALL));
    }
    CHECK(desktop_action(DESK_MODULE,RS_ALL)==1 && modules(0));
    usleep(200000);
    CHECK(desktop_action(DESK_MODULE,256|RS_ALL)==1 && modules(RS_ALL));
    CHECK(desktop_action(DESK_LAUNCH,EW_APP_counter)==1);
    WAIT_FOR(s.windows[EW_APP_counter-1]==1 && s.focused==EW_APP_counter);
    klog("P15_COUNTER_READY\n");
    WAIT_FOR(s.workspace==1);
    CHECK(s.focused==EW_APP_counter);
    for(int i=0;i<3;i++) {
        procinfo_t p;
        CHECK(worker(&p)==1 && proc_check_uuid(p.pid,p.uuid) && !kill(p.pid,SIGKILL));
        CHECK(modules(0));
        if(i<2) CHECK(modules(RS_ALL));
        CHECK(desktop_call(DESK_LIST,0,&s)==1 && s.workspace==1 &&
              s.focused==EW_APP_counter && s.windows[EW_APP_counter-1]==1);
    }
    klog("P15_RECOVERY_OK\n");
    WAIT_FOR(s.workspace==0);
    CHECK(s.focused==EW_APP_counter);
    CHECK(desktop_action(DESK_MODULE,256|RS_ALL)==1 && modules(RS_ALL));
    ew_theme_t initial,restored;
    CHECK(desktop_exchange(DESK_THEME_INFO,0,NULL,&initial,sizeof(initial))==1);
    klog("P15_REARMED\n");
    WAIT_FOR(!s.revision);
    CHECK(theme_blocked());
    CHECK(keys_blocked());
    module_info_t info;
    CHECK(!desktop_action(DESK_MODULE,RS_DOCK));
    CHECK(!desktop_action(DESK_LAUNCH,EW_APP_terminal));
    CHECK(desktop_exchange(DESK_MODULES,0,NULL,&info,sizeof(info))==0);
    usleep(500000);
    procinfo_t p;
    CHECK(worker(&p)==0 && proc_get_uuid(server));
    klog("P15_LOCK_ISOLATED\n");
    WAIT_FOR(s.revision);
    CHECK(desktop_exchange(DESK_THEME_INFO,0,NULL,&restored,sizeof(restored))==1 &&
          !memcmp(&initial,&restored,sizeof(initial)));
    CHECK(modules(RS_ALL) && worker(&p)==1);
    CHECK(s.workspace==0 && s.focused==EW_APP_counter && s.windows[EW_APP_counter-1]==1);
    klog("P15_UNLOCK_OK\n");
    WAIT_FOR(!s.revision);
    CHECK(theme_blocked());
    CHECK(keys_blocked());
    usleep(400000);
    CHECK(worker(&p)==0 && !desktop_action(DESK_MODULE,RS_DOCK));
    klog("P15_SUSPENDED\n");
    WAIT_FOR(s.revision);
    CHECK(desktop_exchange(DESK_THEME_INFO,0,NULL,&restored,sizeof(restored))==1 &&
          !memcmp(&initial,&restored,sizeof(initial)));
    CHECK(modules(RS_ALL) && worker(&p)==1);
    CHECK(s.workspace==0 && s.focused==EW_APP_counter && s.windows[EW_APP_counter-1]==1);
    klog("P15_PASS\n");
    desktop_close(&watch);
    for(;;) usleep(500000);
}
