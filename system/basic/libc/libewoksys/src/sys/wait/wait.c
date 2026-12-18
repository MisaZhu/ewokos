#include <sys/wait.h>
#include <errno.h>
#include <unistd.h>
#include <ewoksys/proc.h>
#include <ewoksys/wait.h>
#include <procinfo.h>
#include <sysinfo.h>
#include <ewoksys/sys.h>

static int wait_reap_child(pid_t pid, int *status) {
    /* A concurrent timed reclaim may already have freed the slot; the child
     * is gone either way, which is what the caller is waiting for. */
    int code = ewok_waitpid(pid);
    if (status != NULL) {
        *status = (code < 0) ? 0 : (code & 0xff);
    }
    return pid;
}

static int wait_match_child(pid_t wanted, procinfo_t *info) {
    int self = getpid();

    if (info->father_pid != self) {
        return 0;
    }
    if (info->type == TASK_TYPE_THREAD) {
        return 0;
    }
    if (wanted > 0 && info->pid != wanted) {
        return 0;
    }
    return 1;
}

static pid_t wait_scan_children(pid_t wanted, int *status, int options, int *has_child) {
    procinfo_t info;

    *has_child = 0;
    uint32_t bound = sys_get_max_task_num();
    for (uint32_t pid = 0; pid < bound; ++pid) {
        if (proc_info(pid, &info) != 0) {
            continue;
        }
        if (!wait_match_child(wanted, &info)) {
            continue;
        }

        *has_child = 1;
        if (info.state == ZOMBIE) {
            return wait_reap_child(info.pid, status);
        }
    }

    if ((options & WNOHANG) != 0) {
        return 0;
    }
    return -2;
}

pid_t waitpid(pid_t pid, int *status, int options) {
    int has_child = 0;
    pid_t res;

    if ((options & ~WNOHANG) != 0) {
        errno = ENOSYS;
        return -1;
    }
    if (pid < -1 || pid == 0) {
        errno = ENOSYS;
        return -1;
    }

    if (pid > 0) {
        procinfo_t info;

        if (proc_info(pid, &info) != 0) {
            /*
             * The kernel reclaims a zombie once it has been dead for
             * ZOMBIE_TIMEOUT and a later fork needs the slot, so a child
             * that exited before this call may already be gone. Report a
             * normal exit instead of ECHILD; exit codes are not available
             * in this path.
             */
            if (status != NULL) {
                *status = 0;
            }
            return pid;
        }
        if (!wait_match_child(pid, &info)) {
            errno = ECHILD;
            return -1;
        }
        if (info.state == ZOMBIE) {
            return wait_reap_child(pid, status);
        }
        if ((options & WNOHANG) != 0) {
            return 0;
        }
        int code = ewok_waitpid(pid);
        if (code < 0) {
            /* Lost the race with the kernel's timed zombie reclaim. */
            if (status != NULL) {
                *status = 0;
            }
            return pid;
        }
        if (status != NULL) {
            *status = (code & 0xff);
        }
        return pid;
    }

    while (1) {
        res = wait_scan_children(pid, status, options, &has_child);
        if (res >= 0) {
            return res;
        }
        if (!has_child) {
            errno = ECHILD;
            return -1;
        }
        usleep(1000);
    }
}

pid_t wait(int *status) {
    return waitpid(-1, status, 0);
}
