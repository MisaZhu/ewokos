/* Disposable QEMU guest only. The probe never sees desktop pixels. */
#include "../session-query.h"
#include <stdio.h>
#define main blit_trial
#define printf klog
#define puts(s) klog("%s\n",s)
#include "../wlblit.c"
#undef main
#undef printf
#undef puts

#define REQUIRE(x) do { if(!(x)) { klog("P20_PROBE_FAIL line=%d errno=%d\n",__LINE__,errno); return 1; } } while(0)

int main(void) {
    int server;
    unsigned uuid;
    REQUIRE(!session_query(0,&server,&uuid) && server>1 && uuid);
    char *cmd[]={"wlblit","cpu",NULL};
    REQUIRE(blit_trial(2,cmd)==0);
    cmd[1]="g2d";
    REQUIRE(blit_trial(2,cmd)==2);
    /* Fill the bounded session link table, with the NSH terminal itself
     * still attached, then release it and query the same compositor. */
    int held[16];
    for(int i=0;i<16;i++) {
        held[i]=socket(AF_UNIX,SOCK_STREAM,0);
        REQUIRE(held[i]>=0 && !connect(held[i],(const struct sockaddr*)&endpoint,sizeof(endpoint)));
        usleep(50000);
    }
    int pid;
    unsigned id;
    REQUIRE(session_query(0,&pid,&id)<0);
    for(int i=0;i<16;i++) close(held[i]);
    usleep(200000);
    REQUIRE(!session_query(0,&pid,&id) && server==pid && uuid==id);
    puts("Pressure probe completed");
    klog("P20_PROBE_OK pid=%d uuid=%u\n",pid,id);
    return 0;
}
