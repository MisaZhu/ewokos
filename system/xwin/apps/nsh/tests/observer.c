// Fixed 2560x1600 desktop, 1080x850 window at (740,457). No pixels or hashes
// are exported. Stable changes in display daemon input are not scanout fences.
#include <display/display.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/kernel_tic.h>
#include <sys/shm.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>

static const volatile uint32_t *surface;
static int width;
static uint64_t now(void) {
    uint64_t n=0;
    kernel_tic_nsec(&n);
    return n/1000;
}
// xserverd emits rows from win_head (back) to win_tail (front).
// Reject ambiguous rows above the target rather than credit their pixels.
static int gallery_pid(char *list) {
    int pid=0;
    while(list && *list) {
        char *row=list;
        list=strchr(row,'\n');
        if(list)*list++=0;
        char *pos=strstr(row,"(x:");
        if(!pos){pid=0;continue;}
        if(strstr(pos,") vis:0 "))continue;
        if(strstr(row,"Native Shell Gallery (x:740, y:457, w:1080, h:850) vis:1 rdy:1")){
            char *next;
            strtol(row,&next,10);
            pid=atoi(next);
            continue;
        }
        if(!pid)continue;
        char *yp=strstr(pos,", y:"), *wp=strstr(pos,", w:"), *hp=strstr(pos,", h:");
        if(!yp || !wp || !hp || !strstr(pos,") vis:1 ")){pid=0;continue;}
        int64_t x=atoi(pos+3),y=atoi(yp+4),w=atoi(wp+4),h=atoi(hp+4);
        if(w>0 && h>0 && x<1820 && x+w>972 &&
           ((y<884 && y+h>594) || (y<1275 && y+h>1155)))pid=0;
    }
    return pid;
}
static int visible(void) {
    char *s=dev_cmd("/dev/x","list");
    int pid=gallery_pid(s);
    free(s);
    return pid;
}
static int pushes(void) {
    char *s=dev_cmd("/dev/disp0","fps");
    if(!s)return -1;
    char *p=strstr(s,"frames=");
    int v=p?atoi(p+7):-1;
    free(s);
    return v;
}
typedef struct {
    unsigned candidate,stable;
    uint64_t previous;
    unsigned n,dt[1200];
} region;
static region tw,an;

static unsigned sample(int y,int height) {
    unsigned h=2166136261u;
    for(int row=0;row<height;row+=4) {
        const volatile uint32_t *p=surface+(457+y+row)*width+740+232;
        for(int x=0;x<848;x+=4)h=(h^p[x])*16777619u;
    }
    return h;
}
static void observe(region *s,unsigned hash,uint64_t t) {
    if(hash==s->candidate && hash!=s->stable){
        if(s->n<1200){
            unsigned dt=s->n?t-s->previous:0;
            unsigned i=s->n++;
            while(i && s->dt[i-1]>dt){s->dt[i]=s->dt[i-1];--i;}
            s->dt[i]=dt;
        }
        s->previous=t;
        s->stable=hash;
    }
    s->candidate=hash;
}
static void report(const char *name,region *s,unsigned elapsed) {
    printf(" %s_n=%u %s_fps100=%u %s_p95=%u %s_max=%u",name,s->n,name,
        (unsigned)(100000000ULL*s->n/elapsed),name,
        s->n>1?s->dt[((s->n-1)*95+99)/100]:0,name,s->n?s->dt[s->n-1]:0);
    s->n=0;
}
// Keep all device IPC on the main thread. The sampling thread only reads
// the shared surface and an expiring visibility lease. A zero deadline
// invalidates the whole segment. A stalled list call cannot renew a lease
// retroactively.
static uint64_t deadline,start,elapsed;
static unsigned n,worst;
static int done;
static void *poll_regions(void *unused) {
    (void)unused;
    uint64_t t=start=now();
    n=worst=0;
    while(t-start<2000000){
        if(now()>=__atomic_load_n(&deadline,__ATOMIC_ACQUIRE))break;
        unsigned a=sample(698,120),b=sample(137,290);
        uint64_t end=now();
        if(end-t>worst)worst=end-t;
        t=end;
        if(!n){
            tw.stable=tw.candidate=a;
            an.stable=an.candidate=b;
        } else {
            observe(&tw,a,t);
            observe(&an,b,t);
        }
        ++n;
        if(t-start>=2000000)break;
        uint64_t spent=now()-t;
        if(spent<1500)usleep(1500-spent);
    }
    elapsed=t-start;
    __atomic_store_n(&done,1,__ATOMIC_RELEASE);
    return NULL;
}
int main(int argc,char **argv) {
    int blocks=argc>1?atoi(argv[1]):20;
    if(blocks<1 || blocks>60)return 1;
    int fd=open("/dev/disp0",O_RDONLY);
    if(fd<0)return 2;
    display_t disp={.fd=fd};
    int h,bpp,bytes=0;
    if(display_info(&disp,&width,&h,&bpp)!=0 || width!=2560 || h<1275)return 3;
    int id=vfs_shm(fd,&bytes);
    if(id<=0 || bytes<0 || (uint64_t)bytes<(uint64_t)width*h*4)return 4;
    surface=shmat(id,NULL,0);
    close(fd);
    if(!surface || surface==(void*)-1)return 5;
    for(int block=0;block<blocks;block++){
        int before=pushes();
        uint64_t checked=now();
        int pid=visible();
        if(!pid){
            // No reads while covered.
            printf("OBS t_ms=%u skip=covered_or_absent\n",(unsigned)kernel_tic_ms(0));
            fflush(stdout);
            usleep(2000000);
            continue;
        }
        pthread_t thread;
        __atomic_store_n(&done,0,__ATOMIC_RELEASE);
        __atomic_store_n(&deadline,checked+220000,__ATOMIC_RELEASE);
        if(pthread_create(&thread,NULL,poll_regions,NULL))return 6;
        int valid=1;
        uint64_t check=now()+100000;
        while(!__atomic_load_n(&done,__ATOMIC_ACQUIRE)){
            uint64_t t=now();
            if(t<check){
                usleep(2000);
                continue;
            }
            check=t+100000;
            if(visible()!=pid || now()>=__atomic_load_n(&deadline,__ATOMIC_ACQUIRE)){
                valid=0;
                __atomic_store_n(&deadline,0,__ATOMIC_RELEASE);
                break;
            }
            __atomic_store_n(&deadline,t+220000,__ATOMIC_RELEASE);
        }
        pthread_join(thread,NULL);
        int after=pushes();
        if(valid && elapsed>=2000000 && visible()==pid){
            printf("OBS t_ms=%u us=%u pid=%d frames=%d..%d samples=%u worst=%u",
                   (unsigned)(start/1000),(unsigned)elapsed,pid,before,after,n,worst);
            report("TW",&tw,elapsed);
            report("AN",&an,elapsed);
            puts("");
        } else {
            tw.n=an.n=0;
            printf("OBS t_ms=%u skip=partial\n",(unsigned)(start/1000));
            if(elapsed<2000000)usleep(2000000-elapsed);
        }
        fflush(stdout);
    }
    shmdt((void*)surface);
    return 0;
}
