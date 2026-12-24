/* Disposable QEMU disk only. Try a second, unprivileged stream while the
 * actual Settings window is focused. An error or disconnect is not a pass. */
#include "../desktop-client.h"
#include "../settings-api.h"
#include <ewoksys/proc.h>
#include <ewoksys/session.h>
#include <stdlib.h>

#define CHECK(x) do { if(!(x)) { klog("P25_FAIL line=%d errno=%d\n",__LINE__,errno); return 1; } } while(0)
#define WAIT(x) do { uint64_t end=kernel_tic_ms(0)+30000; do { \
    usleep(50000); CHECK(kernel_tic_ms(0)<end); \
} while(!(x)); } while(0)

static int probe(unsigned action,unsigned value,const char *binding) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    CHECK(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    pref_request_t r={0x2500+action,action,value,{0}};
    if(binding) strcpy(r.binding,binding);
    word req[64]={1,header(1,3),2,2};
    unsigned n=describe(req+5,EW_TEXT);
    req[4]=header(0,n+3);
    req[n+5]=3;
    req[n+6]=3;
    req[n+7]=header(DESK_PREFS,2+sizeof(r)/4);
    memcpy(req+n+8,&r,sizeof(r));
    int bytes=(n+8)*4+sizeof(r);
    CHECK(send(fd,req,bytes,0)==bytes);
    word buf[512];
    unsigned used=0;
    for(;;) {
        int got=recv(fd,(char*)buf+used,sizeof(buf)-used,0);
        CHECK(got>0);
        used+=got;
        while(used>=8) {
            unsigned len=buf[1]>>16;
            CHECK(len>=8 && len<=sizeof(buf) && !(len%4));
            if(len>used) break;
            if(buf[0]==3) {
                CHECK(buf[1]==header(DESK_PREFS,4) && buf[2]==r.nonce && !buf[3]);
                close(fd);
                return 0;
            }
            used-=len;
            memmove(buf,(char*)buf+len,used);
        }
    }
}

int main(void) {
    session_info_t user;
    CHECK(!session_get_by_name("misa",&user) && user.uid>1 && user.gid>1 &&
          !setgid(user.gid) && !setuid(user.uid) && !setenv("HOME",user.home) &&
          !setenv("USER","misa") && !setenv("NSH_LANG","zh") &&
          !setenv("WAYLAND_DISPLAY","/tmp/wayland-0"));
    int pid=fork();
    CHECK(pid>=0);
    if(!pid) {
        proc_exec("/apps/ewwayd/ewwayd native");
        _exit(127);
    }
    module_info_t m;
    WAIT(desktop_exchange(DESK_MODULES,0,NULL,&m,sizeof(m))==1 && m.active==255);
    CHECK(desktop_action(DESK_LAUNCH,EW_APP_settings)==1);
    desktop_state_t s;
    WAIT(desktop_call(DESK_LIST,0,&s)==1 && s.focused==EW_APP_settings);
    CHECK(!probe(PREF_GET,0,NULL));
    CHECK(!probe(PREF_SHORTCUT,P17_TERMINAL,"Alt+W"));
    CHECK(!probe(PREF_LOCK,0,NULL));
    CHECK(desktop_call(DESK_LIST,0,&s)==1 && s.focused==EW_APP_settings);
    klog("P25_DENIED_OK\n");
    for(;;) usleep(500000);
}
