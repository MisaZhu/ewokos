#include <signal.h>
#include <errno.h>
#include <stddef.h>

static sighandler_t signal_handlers[NSIG] = {
    SIG_DFL, SIG_DFL
};

sighandler_t __sig_get_handler(int signum) {
    if (signum < 0 || signum >= NSIG) {
        return SIG_ERR;
    }
    return signal_handlers[signum];
}

static void do_sys_signal(int signum, void* p) {
    sighandler_t func = (sighandler_t)p;
    func(signum);
}

sighandler_t signal(int signum, sighandler_t handler) {
    sighandler_t old_handler;

    if (signum < 0 || signum >= NSIG) {
        errno = EINVAL;
        return SIG_ERR;
    }
    old_handler = signal_handlers[signum];

    /*
     * POSIX numbers >= SYS_SIG_NUM are inert: the kernel only delivers
     * STOP/KILL, so record the handler in libc without a sys_signal call
     * (which would fail).  Registration succeeds as signal.h promises;
     * the handler simply never runs.
     */
    if (signum >= SYS_SIG_NUM) {
        signal_handlers[signum] = handler;
        return old_handler;
    }

    if(handler == SIG_DFL) {
        if(sys_signal(signum, sys_sig_default, NULL) == NULL) {
            errno = EINVAL;
            return SIG_ERR;
        }
        signal_handlers[signum] = SIG_DFL;
        return old_handler;
    }

    if(handler == SIG_IGN) {
        if(sys_signal(signum, sys_sig_ignore, NULL) == NULL) {
            errno = EINVAL;
            return SIG_ERR;
        }
        signal_handlers[signum] = SIG_IGN;
        return old_handler;
    }

    if(sys_signal(signum, do_sys_signal, handler) == NULL) {
        errno = EINVAL;
        return SIG_ERR;
    }
    signal_handlers[signum] = handler;
    return old_handler;
}
