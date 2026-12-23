#include <signal.h>
#include <errno.h>
#include <ewoksys/syscall.h>

int kill(int pid, int sig) {
    int r = (int)syscall2(SYS_SIGNAL, (ewokos_addr_t)pid, (ewokos_addr_t)sig);
    if (r != 0) {
        /* The kernel reports failure as -1 without an errno of its own. */
        errno = ESRCH;
        return -1;
    }
    return 0;
}
