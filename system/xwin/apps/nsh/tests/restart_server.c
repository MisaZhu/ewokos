/* Only built by the QEMU recovery test in a temporary copy of ewwayd. */
#define main compositor_main
#define native_poll observe_poll
#include "actual.c"
#undef native_poll
#undef main
#include <sys/wait.h>
#include <stdlib.h>
void native_poll(void);

void observe_poll(void) {
    native_poll();
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->fd<0) continue;
#ifdef REJECT_START
        klog("TEST_REJECT_START\n");
        c->peer.failed=1;
#else
        if(!c->pixels) continue;
        if(!strcmp(c->title,"Detach")) {
            for(unsigned j=0;j<CLIENTS;j++) {
                if(i==j || !clients[j].pixels || clients[j].owner!=c->owner) continue;
                if(!queue(&c->peer,c->peer.id[TOP],1,NULL,0)) {
                    klog("TEST_DETACH_SHARED\n");
                    c->title[0]=0;
                }
                break;
            }
        }
        if(!strcmp(c->title,"Restart")) {
            klog("TEST_RESTART\n");
            exit(0);
        }
#endif
    }
}

int main(int argc,char **argv) {
    if(argc!=2 || strcmp(argv[1],"native")) return compositor_main(argc,argv);
    int pid=fork();
    if(pid<0) return 1;
    if(pid) {
        waitpid(pid,NULL,0);
        usleep(300000);
    }
    return compositor_main(argc,argv);
}
