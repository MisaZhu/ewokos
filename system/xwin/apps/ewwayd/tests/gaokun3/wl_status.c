/* A bounded process snapshot. Never emit command lines, titles or pixels. */
#ifndef WL_STATUS_HOST_TEST
#include <procinfo.h>
#include <ewoksys/syscall.h>
#include <ewoksys/session.h>
#endif
#include <sys/stat.h>
#include <errno.h>
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define EW "/home/misa/wlnative/ewwayd"
static int prefix(const char *cmd, const char *pattern) {
    size_t n = strlen(pattern);
    return !strncmp(cmd, pattern, n) && (!cmd[n] || cmd[n] == ' ');
}
static int absent(const char *name) {
    struct stat st;
    return stat(name, &st) < 0 && errno == ENOENT;
}
int main(void) {
    session_info_t user;
    if(session_get_by_name("misa", &user) || user.uid <= 1 || user.gid <= 1) return 1;
    int n = syscall0(SYS_GET_PROCS_NUM);
    if(n <= 0 || n > 16384) return 1;
    n += 64;
    procinfo_t *ps = malloc(n * sizeof(*ps));
    if(!ps) return 1;
    int got = syscall2(SYS_GET_PROCS, n, (ewokos_addr_t)ps);
    if(got <= 0 || got >= n) return 1;
    int ssh = 0, x = 0, compositor = 0, notes = 0, calc = 0, bad = 0, guard = 0;
    for(int i = 0; i < got; ++i) {
        procinfo_t *p = ps + i;
        if(p->type != TASK_TYPE_PROC || p->state == ZOMBIE || p->state == UNUSED) continue;
        p->cmd[sizeof(p->cmd)-1] = 0;
        if(prefix(p->cmd, "/sbin/sshd")) ++ssh;
        if(prefix(p->cmd, "/sbin/wl_once")) ++guard;
        if(prefix(p->cmd, "/drivers/xserverd") || !strncmp(p->cmd, "/sbin/x/", 8) ||
           prefix(p->cmd, "/bin/x/xsession")) ++x;
        if(!prefix(p->cmd, EW)) continue;
        if(p->uid != user.uid || p->gid != user.gid) ++bad;
        if(prefix(p->cmd, EW " gk-native")) ++compositor;
        if(prefix(p->cmd, EW " app notes")) ++notes;
        if(prefix(p->cmd, EW " app calc")) ++calc;
    }
    free(ps);
    int consumed = absent("/etc/init0.rd");
    int ok = consumed && guard == 1 && ssh && !x && absent("/dev/x") && !bad && compositor == 1;
    printf("WL_STATUS ok=%d consumed=%d guard=%d ssh=%d x=%d native=%d wrong_user=%d notes=%d calc=%d\n",
           ok, consumed, guard, ssh, x, compositor, bad, notes, calc);
    return !ok;
}
