#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <unistd.h>
#include <stdlib.h>
#ifdef WL_P10_BOOT
#include "supervisor.h"
#endif

/* Fixed account and executable. Only this small launcher receives the
 * image's setuid capability, revoked by setuid before the compositor exec. */
int main(void) {
    session_info_t user;
    if(session_get_by_name("misa",&user) || user.uid<=1 || user.gid<=1 ||
            setgid(user.gid) || setuid(user.uid) ||
            getuid()!=(uid_t)user.uid || getgid()!=(gid_t)user.gid ||
            setenv("HOME",user.home) || setenv("USER","misa") ||
#ifdef WL_GK_DESKTOP_V2
            setenv("NSH_LANG","zh") ||
#endif
            setenv("WAYLAND_DISPLAY","/tmp/wayland-0")) {
        klog("WL_SESSION_FAILED\n");
        return 1;
    }
    klog("WL_SESSION uid=%d gid=%d\n",getuid(),getgid());
#ifdef WL_P10_BOOT
    return supervise();
#else
    return proc_exec("/apps/ewwayd/ewwayd native");
#endif
}
