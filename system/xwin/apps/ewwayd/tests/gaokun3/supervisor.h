/* Called after dropping to misa, from a foreground shell command.
 * The following lines of the same script start only the Misa desktop stack.
 * Do not return to that shell while the compositor may own the display. */
#ifndef WL_WATCH_TEST
#include <ewoksys/wait.h>
#include <signal.h>
#include "../../session-query.h"
#endif
#ifdef WL_BOOT_VIRT
#define READY_LIMIT_MS 5000
#define NATIVE_P10 "/apps/ewwayd/ewwayd native"
#else
#define READY_LIMIT_MS 60000
#ifdef WL_GK_DESKTOP_V2
#define NATIVE_P10 "/apps/ewwayd/ewwayd gk-native"
#else
#define NATIVE_P10 "/home/misa/wlp10/ewwayd gk-native"
#endif
#endif
static int supervise(void) {
    int child=fork();
    if(child<0) return 1;
    if(!child) {
        proc_exec(NATIVE_P10);
        _exit(1);
    }
    uint64_t deadline=kernel_tic_ms(0)+READY_LIMIT_MS;
    for(;;) {
        procinfo_t p;
        if(proc_info(child,&p) || p.father_pid!=getpid() ||
           p.state==ZOMBIE || p.state==UNUSED) break;
        int pid=0;
        unsigned uuid=0;
        if(!session_query(0,&pid,&uuid) && pid==child && uuid &&
           proc_check_uuid(child,uuid)) {
            klog("WL_BOOT ready pid=%d uuid=%u\n",pid,uuid);
            break;
        }
        if(kernel_tic_ms(0)>=deadline) {
            /* Exec changes the UUID. Check fresh ownership and identity
             * immediately before signalling our unprivileged child. */
            if(!proc_info(child,&p) && p.father_pid==getpid() &&
               p.uuid && proc_check_uuid(child,p.uuid)) {
                klog("WL_BOOT timeout pid=%d\n",child);
                kill(child,SYS_SIG_KILL);
            }
            break;
        }
        usleep(250000);
    }
    ewok_waitpid(child);
    klog("WL_BOOT fallback=misa\n");
    return 1;
}
