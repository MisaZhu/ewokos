/* Host-only process snapshots for the diagnostics used during one-shot boot. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <sys/stat.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>

typedef struct { int uid, gid; } session_info_t;
typedef struct { int uid, gid, type, state; char cmd[256]; } procinfo_t;
typedef uintptr_t ewokos_addr_t;
enum { TASK_TYPE_PROC, UNUSED, ZOMBIE };
static procinfo_t tasks[] = {
    {0,0,0,3,"/sbin/wl_once"},
    {0,0,0,3,"/sbin/sshd 22 "},
    {100,100,0,3,"/home/misa/wlnative/ewwayd gk-native"},
    {100,100,0,3,"/home/misa/wlnative/ewwayd app notes "},
    {100,100,0,3,"/home/misa/wlnative/ewwayd app calc"},
    {100,100,1,3,"/home/misa/wlnative/ewwayd gk-native"},
    {0,0,0,ZOMBIE,"/drivers/xserverd /dev/x"},
};
static int present;
static int mock_stat(const char *name, struct stat *st) {
    (void)st;
    errno = ENOENT;
    return present && !strcmp(name, "/etc/init0.rd") ? 0 : -1;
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
    assert(!run_status());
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
