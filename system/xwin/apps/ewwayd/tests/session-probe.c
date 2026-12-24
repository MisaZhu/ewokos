/* QEMU-only supervisor installed in a disposable rootfs by test_p4.py. */
#include "session-query.h"
#include <stdlib.h>
#ifndef DEPLOY
#define DEPLOY "/home/misa/wlp5/"
#endif
#define APP DEPLOY "ewwayd"
#define REQUIRE(x) do { if(!(x)) { klog("SESSION_FAIL line=%d errno=%d\n",__LINE__,errno); return 1; } } while(0)

int main(int argc,char **argv) {
    if(argc && !strcmp(argv[0],DEPLOY "wlnsh")) {
        /* Simulate direct execution under the long pathname, then a
         * concurrent launch request followed by abnormal pre-map exit. */
        REQUIRE(argc==2 && !strcmp(argv[1],"/apps/nsh/res/App.tsx"));
        int accepted;
        word index;
        REQUIRE(!session_query(3,&accepted,&index) && accepted && index==3);
        klog("SESSION_ALIAS_OK\n");
        return 1;
    }
    if(argc && !strcmp(argv[0],DEPLOY "palette")) {
        klog("SESSION_DELAYED\n");
        usleep(5000000);
        return 0;
    }
    int server=fork();
    REQUIRE(server>=0);
    if(!server) return proc_exec(APP " gk-native");
    unsigned uuid=0;
    int pid=0;
    for(int i=0;i<200 && session_query(0,&pid,&uuid);i++) usleep(100000);
    REQUIRE(pid==server && uuid && proc_get_uuid(pid)==uuid);
    klog("SESSION_HEALTH_OK\n");
    int accepted;
    word index;
    REQUIRE(!session_query(99,&accepted,&index) && !accepted);
    int child=fork();
    REQUIRE(child>=0);
    if(!child) return proc_exec(APP " launch notes");
    usleep(1500000);
    REQUIRE(!session_query(1,&accepted,&index) && accepted && index==1);
    REQUIRE(!session_query(4,&accepted,&index) && accepted && index==4);
    usleep(6500000);
    int alias=fork();
    REQUIRE(alias>=0);
    if(!alias) return proc_exec(DEPLOY "wlnsh /apps/nsh/res/App.tsx");
    usleep(1500000);
    int held[15];
    for(int i=0;i<15;i++) {
        held[i]=socket(AF_UNIX,SOCK_STREAM,0);
        REQUIRE(held[i]>=0 && !connect(held[i],(const struct sockaddr*)&endpoint,sizeof(endpoint)));
        usleep(30000);
    }
    REQUIRE(session_query(0,&pid,&uuid)<0);
    klog("SESSION_LIMIT_OK\n");
    usleep(16500000);
    for(int i=0;i<15;i++) {
        char byte;
        REQUIRE(recv(held[i],&byte,1,MSG_DONTWAIT)==0);
        close(held[i]);
    }
    REQUIRE(!session_query(0,&pid,&uuid) && pid==server && uuid==proc_get_uuid(server));
    REQUIRE(!session_query(1,&accepted,&index) && accepted && index==1);
    klog("SESSION_RECOVERED\n");
    /* The supervisor must outlive the compositor in this disposable VM. */
    for(;;) usleep(1000000);
    return 0;
}
