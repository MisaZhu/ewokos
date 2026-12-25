/* cc -Wall -Wextra -Werror -fsanitize=address,undefined tests/app.c -o /tmp/btop-app && /tmp/btop-app
 * Use synthetic processes only. No host signal is ever delivered. */
#include <assert.h>
#include <stdint.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include "../btop.h"

enum { TASK_TYPE_PROC=0, CREATED=1, ZOMBIE=7 };
typedef struct {
    int pid, uid, type, state, father_pid;
    uint32_t uuid;
    char cmd[256];
} procinfo_t;
static procinfo_t job={.pid=42,.uid=7,.state=3,.uuid=12,.cmd="/bin/sleep 300"};
static int signals;
static int proc_info(int pid, procinfo_t *p) {
    if (pid==10) *p=(procinfo_t){.pid=10,.father_pid=20};
    else if (pid==20) *p=(procinfo_t){.pid=20,.father_pid=1};
    else if (pid==job.pid) *p=job;
    else return -1;
    return 0;
}
static int proc_check_uuid(int pid, uint32_t uuid) {
    return pid==job.pid && uuid==job.uuid;
}
#define klog(...) ((void)0)
#define getuid() 7
#define getpid() 10
#define kill(pid,sig) (signals++,0)
#define main btop_main
#include "../main.c"
#undef main

int bt_collect(bt_sample *s) {
    static bt_proc tasks[]={
        {.pid=22,.ppid=1,.cpu=10,.uuid=11,.name="shell",.user="misa"},
        {.pid=42,.ppid=22,.cpu=30,.uuid=12,.name="sleep",.cmd="/bin/sleep 300"},
        {.pid=43,.ppid=22,.cpu=25,.uuid=13,.name="cat",.mem=65536},
        {.pid=50,.ppid=43,.cpu=15,.uuid=14,.name="grep"},
        {.pid=51,.ppid=52,.cpu=20,.uuid=15,.name="cycle1"},
        {.pid=52,.ppid=51,.cpu=20,.uuid=16,.name="cycle2"}
    };
    s->procs=tasks;
    s->count=6;
    return 0;
}
void bt_free(bt_sample *s) { *s=(bt_sample){0}; }
void bt_record(const bt_sample *s) { (void)s; }
int bt_draw(char *b,int cap,const bt_sample *s,bt_view *v) {
    (void)b; (void)cap; (void)s; (void)v;
    return -1;
}

int main(void) {
    view.rows=21; view.cols=120;
    assert(!refresh() && view.shown==6 && selected()->pid==42);
    key(RIGHT);
    assert(view.sort==BT_SORT_MEM && selected()->pid==43);
    key('r');
    assert(view.reverse && selected()->pid==22);
    key('e');
    assert(view.shown==6 && view.depth[0]==0 && view.depth[1]==1);
    key(' ');
    assert(view.shown==3);
    key('f'); key('S'); key('L');
    assert(view.shown==1 && selected()->pid==42);
    key(27);
    assert(view.shown==3 && !*view.filter);
    key(' ');
    assert(view.shown==6);
    key('/'); key('3'); key('0'); key('0'); key('\r');
    assert(view.shown==1 && selected()->pid==42);
    key('\n');
    assert(view.mode==BT_DETAIL);
    key('k');
    assert(view.mode==BT_KILL);
    key('n');
    assert(!signals && view.mode==BT_NORMAL);
    key('t'); ++job.uuid; key('y');
    assert(!signals);
    --job.uuid;
    key('k'); key('y');
    assert(signals==1);
    assert(!allowed(20,12) && !allowed(10,12));
    ++job.uid;
    assert(!allowed(42,12));
    assert(!user_job("/apps/ewwayd/ewwayd"));
    assert(!user_job("/apps/nsh/nsh --p11 desktop"));
    assert(!user_job("/bin/shell"));
    assert(!user_job("/bin/tmux --serve 0"));
    key(DEL); key(END_KEY);
    assert(view.shown==6 && view.selected==5);
    key('u'); assert(view.paused);
    key('u'); assert(!view.paused);
    key('p'); key('p'); key('4');
    assert(view.boxes==BT_PROC);
    assert(escape_key("[A")==UP && escape_key("[6~")==PGDN && escape_key("OP")=='h');
    key('q');
    assert(done);
    free(view.order);
    puts("PASS btop sorting, cyclic trees, folding, filter, stale PID, confirmation and keys");
    return 0;
}
