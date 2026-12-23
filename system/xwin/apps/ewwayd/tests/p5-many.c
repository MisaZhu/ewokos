/* Installed only in a temporary QEMU rootfs, after wlsession drops privileges. */
#include <ewwl.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <sys/mman.h>
#include <unistd.h>
#include <stdlib.h>

enum { N=12, W=240, H=160 };
#define CHECK(x) do { if(!(x)) { klog("MANY_FAIL line=%d pid=%d\n",__LINE__,getpid()); return 1; } } while(0)

static int window(int i,int *barrier) {
    ewwl_t *c=NULL;
    for(int retry=0; !c && retry<200; retry++) {
        c=ewwl_open("Notes",W,H);
        if(!c) usleep(50000);
    }
    CHECK(c);
    int sent=0;
    while(!__atomic_load_n(&barrier[N],__ATOMIC_ACQUIRE)) {
        ewwl_event_t e;
        int n=ewwl_poll(c,&e);
        CHECK(n>=0);
        if(n && e.type==EWWL_FRAME) {
            CHECK(sent);
            klog("MANY_FRAME slot=%d pid=%d\n",i,getpid());
            __atomic_store_n(barrier+i,1,__ATOMIC_RELEASE);
        }
        if(!sent && ewwl_ready(c)) {
            CHECK(ewwl_width(c)==W && ewwl_height(c)==H);
            uint32_t *pixels=malloc(W*H*sizeof(*pixels));
            CHECK(pixels);
            for(int j=0;j<W*H;j++) pixels[j]=0xff304078u+i*0x0c0402;
            CHECK(!ewwl_present(c,pixels));
            free(pixels);
            sent=1;
        }
        if(!n) usleep(10000);
    }
    ewwl_close(c);
    klog("MANY_CLOSED slot=%d pid=%d\n",i,getpid());
    return 0;
}

int main(void) {
    int server=fork();
    CHECK(server>=0);
    if(!server) return proc_exec("/apps/ewwayd/server native");
    int fd=memfd_create("barrier",0);
    CHECK(fd>=0 && !ftruncate(fd,4096));
    int *barrier=mmap(NULL,4096,PROT_READ|PROT_WRITE,MAP_SHARED,fd,0);
    CHECK(barrier!=MAP_FAILED && barrier);
    close(fd);
    for(int i=0;i<N;i++) {
        int pid=fork();
        CHECK(pid>=0);
        if(!pid) return window(i,barrier);
    }
    for(int i=0;i<N;i++)
        while(!__atomic_load_n(barrier+i,__ATOMIC_ACQUIRE)) usleep(10000);
    klog("MANY_READY\n");
    __atomic_store_n(&barrier[N],1,__ATOMIC_RELEASE);
    for(;;) usleep(1000000);
}
