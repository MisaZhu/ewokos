/* Host-only process snapshots for the diagnostics used during one-shot boot. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>

typedef struct { int uid, gid; } session_info_t;
typedef struct { int uid, gid, type, state; char cmd[256]; int pid; unsigned uuid; } procinfo_t;
typedef uintptr_t ewokos_addr_t;
enum { TASK_TYPE_PROC, UNUSED, ZOMBIE };
static procinfo_t tasks[] = {
    {0,0,0,3,"/sbin/wl_once",0,0},
    {0,0,0,3,"/sbin/sshd 22 ",0,0},
    {100,100,0,3,"/home/misa/wlnative/ewwayd gk-native",0,0},
    {100,100,0,3,"/home/misa/wlnative/ewwayd app notes ",0,0},
    {100,100,0,3,"/home/misa/wlnative/ewwayd app calc",0,0},
    {100,100,1,3,"/home/misa/wlnative/ewwayd gk-native",0,0},
    {0,0,0,ZOMBIE,"/drivers/xserverd /dev/x",0,0},
    {100,100,0,3,"/home/misa/wlp4/wlnsh --activity",0,0},
    {100,100,0,3,"/home/misa/wlp4/wlnsh --gallery",0,0},
    {100,100,0,3,"/home/misa/wlp4/wlnsh --gomoku",0,0},
    {100,100,0,3,"/home/misa/wlp4/wlnsh",0,0},
    {100,100,0,3,"/home/misa/wlp4/palette",0,0},
};
static int present;
static unsigned handshake=902;
static int probe(int *pid,unsigned *uuid) {
    *pid=102;
    *uuid=handshake;
    return handshake ? 0:-1;
}
static int mock_stat(const char *name, struct stat *st) {
    (void)st;
    errno = ENOENT;
    if(present && !strcmp(name,"/etc/init0.rd")) return 0;
    if(present==2 && !strcmp(name,"/etc/wl_keep")) return 0;
    return -1;
}
static int session_get_by_name(const char *name, session_info_t *u) {
    assert(!strcmp(name,"misa"));
    u->uid = u->gid = 100;
    return 0;
}
#define syscall0(code) ((int)(sizeof(tasks)/sizeof(tasks[0])))
#define syscall2(code,n,p) (memcpy((void*)(p),tasks,sizeof(tasks)), syscall0(code))
#define stat(n,s) mock_stat(n,s)
#define main run_status
#include "wl_status.c"
#undef main
int main(void) {
    for(unsigned i = 0; i < sizeof(tasks)/sizeof(*tasks); ++i) {
        tasks[i].pid = 100+i;
        tasks[i].uuid = 900+i;
    }
    assert(!run_status());
    strcpy(tasks[2].cmd, EW " gk-native extra");
    assert(run_status());
    strcpy(tasks[2].cmd, EW " gk-native");
    strcpy(tasks[7].cmd, EW4 " gk-native");
    assert(!run_status()); /* fork still has the listener command */
    handshake=903;
    assert(run_status());
    handshake=0;
    assert(run_status());
    handshake=902;
    assert(version(P13 "ewwayd gk-native")==13 && !version(P13 "ewwayd-old"));
    assert(version(P13 "wlnsh --p11 desktop")==13 && !version("/home/misa/wlp130/wlnsh"));
    assert(mode_index(P13 "wlnsh --p11 terminal")==1 && mode_index(P13 "wlnsh --p11 terminal extra")==-1);
    strcpy(tasks[2].cmd,P13 "ewwayd gk-native");
    strcpy(tasks[7].cmd,P13 "wlnsh --p11 desktop");
    assert(!run_status());
    strcpy(tasks[8].cmd,P13 "wlnsh --p11 desktop");
    assert(run_status());
    strcpy(tasks[7].cmd,P13 "wlnsh --p11 terminal");
    strcpy(tasks[8].cmd,P13 "wlnsh --p11 terminal");
    assert(!run_status());
    strcpy(tasks[8].cmd,P12 "wlnsh --p11 terminal");
    assert(run_status());
    strcpy(tasks[8].cmd,NSH " --gallery");
    assert(version(P12 "ewwayd gk-native")==12 && !version(P12 "ewwayd-old"));
    assert(mode_index(P12 "wlnsh --p11 settings")==2 && mode_index(P12 "wlnsh --p11 media ")==8);
    strcpy(tasks[2].cmd,P12 "ewwayd gk-native");
    strcpy(tasks[7].cmd,P12 "wlnsh --p11 desktop");
    assert(!run_status());
    strcpy(tasks[7].cmd,P12 "wlnsh --p11 notes");
    assert(run_status());
    assert(version(P11 "ewwayd gk-native")==11 && !version(P11 "ewwayd-old"));
    assert(mode_index(P11 "wlnsh --p11 files")==0 && mode_index(P11 "wlnsh --p11 media ")==8);
    assert(mode_index(P11 "wlnsh --p11 files extra")==-1);
    strcpy(tasks[2].cmd,P11 "ewwayd gk-native");
    strcpy(tasks[7].cmd,P11 "wlnsh --p11 desktop");
    assert(!run_status());
    strcpy(tasks[7].cmd,P11 "wlnsh --p11 notes");
    assert(run_status()); /* native + TSX Notes */
    assert(version(WLF "ewwayd gk-native")==10 && !version(WLF "ewwayd-old"));
    assert(mode_index(WLF "daily files")==0 && mode_index(WLF "online browser")==7);
    strcpy(tasks[2].cmd,WLF "ewwayd gk-native");
    strcpy(tasks[7].cmd,WLF "daily editor");
    assert(!run_status());
    assert(version(EW10)==10 && !version(EW10 "-old") && !version("/home/misa/wlp100/ewwayd"));
    assert(mode_index(P10 "daily files")==0 && mode_index(P10 "online browser")==7);
    strcpy(tasks[2].cmd, EW10 " gk-native");
    strcpy(tasks[7].cmd, P10 "daily editor");
    assert(!run_status());
    strcpy(tasks[0].cmd,"/sbin/wl_boot");
    present=1;
    assert(run_status());
    present=2;
    assert(!run_status());
    present=0;
    strcpy(tasks[0].cmd,"/sbin/wl_once");
    strcpy(tasks[8].cmd, P9 "daily editor");
    assert(run_status());
    strcpy(tasks[8].cmd, NSH " --gallery");
    assert(version(EW9 " gk-native")==9 && version(P9 "wlnsh ")==9 && version(P9 "palette")==9);
    assert(!version("/home/misa/wlp90/ewwayd gk-native") && !version(EW9 "-old gk-native"));
    assert(mode_index(P9 "daily terminal ")==1 && mode_index(P9 "daily editor /home/misa/test.txt")==4);
    assert(mode_index(P9 "online media")==8 && mode_index(P9 "online files")==-1);
    assert(mode_index(P9 "daily files-old")==-1 && mode_index(P9 "daily-old editor")==-1);
    strcpy(tasks[2].cmd, EW9 " gk-native");
    strcpy(tasks[7].cmd, P9 "daily editor /tmp/private");
    assert(!run_status());
    strcpy(tasks[8].cmd, P9 "daily editor");
    assert(run_status());
    strcpy(tasks[8].cmd, NSH " --gallery");
    strcpy(tasks[7].cmd, EW4 " gk-native");
    assert(version(EW8 " gk-native")==8 && version(P8 "wlnsh ")==8 && version(P8 "palette")==8);
    assert(!version("/home/misa/wlp80/ewwayd gk-native") && !version(EW8 "-old gk-native"));
    strcpy(tasks[2].cmd, EW8 " gk-native");
    assert(!run_status());
    assert(version(EW7 " gk-native")==7 && version(P7 "wlnsh ")==7 && version(P7 "palette")==7);
    assert(!version("/home/misa/wlp70/ewwayd gk-native") && !version(EW7 "-old gk-native"));
    strcpy(tasks[2].cmd, EW7 " gk-native");
    assert(!run_status());
    assert(version(EW6 " gk-native")==6 && version(P6 "wlnsh ")==6 && version(P6 "palette")==6);
    assert(!version("/home/misa/wlp60/ewwayd gk-native") && !version(EW6 "-old gk-native"));
    assert(version(EW4)==4 && version(EW5)==5 && !version(EW));
    strcpy(tasks[2].cmd, EW6 " gk-native ");
    strcpy(tasks[7].cmd, EW5 " gk-native");
    strcpy(tasks[10].cmd, P6 "wlnsh /apps/nsh/res/App.tsx ");
    assert(!run_status());
    strcpy(tasks[7].cmd, P5 "wlnsh");
    assert(run_status()); /* duplicate counter across two deployments */
    strcpy(tasks[7].cmd, EW4 " gk-native");
    strcpy(tasks[10].cmd, NSH);
    strcpy(tasks[2].cmd, EW5 " gk-native");
    assert(!run_status());
    strcpy(tasks[7].cmd, NSH " --activity");
    strcpy(tasks[2].cmd, EW4 " gk-native");
    strcpy(tasks[3].cmd, EW4 " app notes");
    strcpy(tasks[4].cmd, EW4 " app calc");
    assert(!run_status());
    strcpy(tasks[7].cmd, NSH " --gallery");
    assert(run_status());
    strcpy(tasks[7].cmd, NSH " --activity");
    tasks[7].gid = 0;
    assert(run_status());
    tasks[7].gid = 100;
    tasks[6].state = 3;
    assert(run_status());
    tasks[6].state = ZOMBIE;
    tasks[2].uid = 0;
    assert(run_status());
    tasks[2].uid = 100;
    present = 1;
    assert(run_status());
    present = 0;
    tasks[2].state = ZOMBIE;
    assert(run_status());
    return 0;
}
