/* Substitute for ewwayd only in test_wayland_services.py's private guest. */
#include "../services.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <string.h>
#include <fcntl.h>
#include <ewoksys/proto.h>
#include <ewoksys/proc.h>
#include <sysinfo.h>
#include <ewoksys/vdevice.h>
#include <unistd.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { klog("SERVICES_FAIL line=%d\n",__LINE__); services_finish(); return 1; } } while(0)

#ifdef SERVICE_WATCHDOG_TEST
/* Only the second failed timed read in the absent-device guest hangs.
 * The unmodified worker should exit itself and be reaped by services_tick. */
int __real_dev_cntl(const char *,int,proto_t *,proto_t *);
int __wrap_dev_cntl(const char *path,int code,proto_t *in,proto_t *out) {
    static int failed;
    int rc=__real_dev_cntl(path,code,in,out);
    if(rc && !strcmp(path,"/dev/time") && ++failed==2) {
        klog("SERVICES_STALLED\n");
        for(;;) usleep(50000);
    }
    return rc;
}
#endif

static int await_volume(int wanted) {
    uint64_t until=kernel_tic_ms(0)+6000;
    while(kernel_tic_ms(0)<until) {
        services_tick();
        if(services_get()->volume==wanted) return 1;
        usleep(30000);
    }
    return 0;
}

enum { PCM_FREE=0xf1, CAPTURE_FREE=0xf5, SET_VOLUME=0xf8, GET_VOLUME=0xf9, STATS=0xfa };
static int control(int op,int value) {
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    if(value>=0) PF->addi(&in,value);
    int rc=dev_cntl("/dev/sound0",op,&in,&out);
    PF->clear(&in);
    PF->clear(&out);
    return rc;
}

/* Test-only replacement of wlsession in a private disk. Drop privileges
 * before exercising the ordinary helper and compositor pathways. */
static int isolation(int absent) {
    if(absent) {
        CHECK(!setgid(100) && !setuid(100));
        return proc_exec("/apps/ewwayd/ewwayd absent");
    }
    int fd=open("/dev/sound0",O_RDWR);
    CHECK(fd>=0 && !control(STATS,-1));
    int pid=fork();
    CHECK(pid>=0);
    if(!pid) {
        CHECK(!setgid(100) && !setuid(100) && getuid()==100);
        CHECK(control(GET_VOLUME,-1)<0 && control(SET_VOLUME,55)<0);
        CHECK(control(PCM_FREE,-1)<0 && control(CAPTURE_FREE,-1)<0);
        klog("SERVICES_DENIED_FOREIGN_UID\n");
        _exit(0);
    }
    int status=-1;
    CHECK(waitpid(pid,&status,0)==pid && !status && !control(STATS,-1));
    close(fd);
    CHECK(!setgid(100) && !setuid(100) && getuid()==100);
    return proc_exec("/apps/ewwayd/ewwayd native");
}

int main(int argc,char **argv) {
    if(!strcmp(argv[0],"/bin/wlsession")) return isolation(argc==2 && !strcmp(argv[1],"absent"));
    if(argc==5 && !strcmp(argv[1],"services")) return services_worker(argc,argv);
    CHECK(getuid()>1);
    services_init(argv[0]);
    const service_state_t *s=services_get();
    if(argc==2 && !strcmp(argv[1],"absent")) {
        uint64_t deadline=kernel_tic_ms(0)+3000;
        while(kernel_tic_ms(0)<deadline) {
            services_tick();
            CHECK(!s->clock[0] && !s->date[0] && s->volume<0 && services_set_volume(1)<0);
            usleep(30000);
        }
#ifdef SERVICE_WATCHDOG_TEST
        deadline=kernel_tic_ms(0)+10000;
        while(!s->unread && kernel_tic_ms(0)<deadline) {
            services_tick();
            usleep(50000);
        }
        CHECK(s->unread && services_save(1)<0);
        /* worker exits seven seconds after the second query */
        while(kernel_tic_ms(0)<deadline) {
            services_tick();
            usleep(50000);
        }
        /* EwokOS waitpid(-1, WNOHANG) returns 0 even with no children. */
        for(int pid=0;pid<MAX_PROC_NUM;pid++) {
            procinfo_t p;
            CHECK(proc_info(pid,&p) || p.father_pid!=getpid() || p.type==TASK_TYPE_THREAD);
        }
        klog("SERVICES_REAPED\n");
#endif
        services_finish();
        klog("SERVICES_ABSENT_OK\n");
        return 0;
    }
    uint64_t until=kernel_tic_ms(0)+10000;
    while(!s->clock[0] && kernel_tic_ms(0)<until) {
        services_tick();
        usleep(30000);
    }
    CHECK(strlen(s->clock)==5 && s->clock[2]==':' && strlen(s->date)==10);
    CHECK(s->battery<0 && !s->network[0] && s->brightness<0 && !s->brightness_control);
    CHECK(services_set_brightness(50)<0);
    int old=s->volume;
    CHECK(old>=0 && old<=100 && services_set_volume(101)<0);
    CHECK(control(SET_VOLUME,-1)<0 && control(PCM_FREE,-1)<0);
    int owner=open("/dev/sound0",O_RDWR);
    CHECK(owner>=0 && !control(STATS,-1));
    int pid=fork();
    CHECK(pid>=0);
    if(!pid) {
        services_child_close();
        CHECK(!control(GET_VOLUME,-1));
        CHECK(control(PCM_FREE,-1)<0 && control(CAPTURE_FREE,-1)<0 && control(STATS,-1)<0);
        klog("SERVICES_DENIED_NONOWNER_PCM\n");
        _exit(0);
    }
    int child=-1;
    CHECK(waitpid(pid,&child,0)==pid && !child);
    /* Configure one PCM stream, then keep writing without reopening or
     * preparing again across the mixer's changes. */
    int cfg[]={16,48000,2,512,4,0,0};
    proto_t in,out;
    PF->init(&in);
    PF->init(&out);
    PF->add(&in,cfg,sizeof(cfg));
    CHECK(!dev_cntl("/dev/sound0",0xf0,&in,&out) && proto_read_int(&out)==0);
    PF->clear(&out);
    PF->clear(&in);
    static char period[2048];
    CHECK(write(owner,period,sizeof(period))==sizeof(period));
    int test=old==37 ? 59:37;
    CHECK(!services_set_volume(test) && await_volume(test));
    CHECK(write(owner,period,sizeof(period))==sizeof(period));
    CHECK(!services_set_volume(old) && await_volume(old));
    CHECK(write(owner,period,sizeof(period))==sizeof(period));
    CHECK(!control(STATS,-1));
    close(owner);
    CHECK(!s->unread);
    services_notify("Playback","Audio back online");
    CHECK(s->unread==1 && s->count==1 && s->notices[0].time[0]);
    services_read();
    CHECK(!s->unread && s->count==1);
    services_clear();
    CHECK(!s->count);
    services_finish();
    int status=-1;
    CHECK(waitpid(-1,&status,0)>0 && !status);
    klog("SERVICES_OK\n");
    return 0;
}
