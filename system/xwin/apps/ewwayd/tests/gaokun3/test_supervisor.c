#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#define WL_WATCH_TEST
enum { UNUSED,ZOMBIE,LIVE,SYS_SIG_KILL };
typedef struct { int father_pid,state; unsigned uuid; } procinfo_t;
static int child, state, reply, waited, signalled, live;
static uint64_t now;
static int fork(void) { return child; }
static int getpid(void) { return 6; }
static int proc_info(int pid,procinfo_t *p) {
    assert(pid==7);
    *p=(procinfo_t){6,state,100};
    return 0;
}
static int session_query(unsigned a,int *pid,unsigned *uuid) {
    assert(!a);
    *pid=reply==1 ? 8:7;
    *uuid=reply==2 ? 99:100;
    return reply<0 ? -1:0;
}
static int proc_check_uuid(int pid,unsigned uuid) { return live && pid==7 && uuid==100; }
static void kill(int pid,int sig) { assert(pid==7 && sig==SYS_SIG_KILL); ++signalled; }
static void ewok_waitpid(int pid) { assert(pid==7); ++waited; }
#define kernel_tic_ms(a) now
#define usleep(t) (now+=(t)/1000)
#define klog(...) ((void)0)
#define proc_exec(cmd) abort()
#define _exit(code) abort()
#include "supervisor.h"
int main(void) {
#ifdef WL_GK_DESKTOP_V2
    assert(!strcmp(NATIVE_P10,"/apps/ewwayd/ewwayd gk-native"));
#else
    assert(!strcmp(NATIVE_P10,"/home/misa/wlp10/ewwayd gk-native"));
#endif
    child=-1;
    assert(supervise() && !waited);
    child=7; state=ZOMBIE;
    assert(supervise() && waited==1 && !signalled);
    state=LIVE; live=1;
    assert(supervise() && waited==2 && !signalled && !now);
    for(reply=-1;reply<=2;reply++) {
        if(!reply) continue;
        now=signalled=waited=0;
        assert(supervise() && waited==1 && signalled==1 && now==60000);
    }
    live=signalled=waited=0;
    assert(supervise() && waited==1 && !signalled);
}
