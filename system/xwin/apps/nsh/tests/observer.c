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

static const volatile uint32_t *surface;
static int width;
static uint64_t now(void) {
    uint64_t n=0;
    kernel_tic_nsec(&n);
    return n/1000;
}
static int visible(void) {
    char *s=dev_cmd("/dev/x","list");
    if(!s)return 0;
    int match=strstr(s,"Native Shell Gallery (x:740, y:457, w:1080, h:850) vis:1 rdy:1")!=NULL;
    free(s);
    return match;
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
    printf(" %s_n=%u fps100=%u p95=%u max=%u",name,s->n,
        (unsigned)(100000000ULL*s->n/elapsed),
        s->n>1?s->dt[((s->n-1)*95+99)/100]:0,s->n?s->dt[s->n-1]:0);
    s->n=0;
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
    int active=0;
    uint64_t check=0;
    for(int block=0;block<blocks;block++){
        int before=pushes();
        uint64_t start=now(),t=start;
        unsigned n=0,worst=0;
        while(t-start<2000000){
            if(t>=check){
                int show=visible();
                if(show && !active){
                    tw.stable=tw.candidate=sample(698,120);
                    an.stable=an.candidate=sample(137,290);
                }
                active=show;
                check=t+200000;
            }
            if(!active){usleep(100000);t=now();continue;}
            usleep(2000);
            unsigned a=sample(698,120),b=sample(137,290);
            uint64_t end=now();
            if(end-t>worst)worst=end-t;
            t=end;
            observe(&tw,a,t);
            observe(&an,b,t);
            ++n;
        }
        int after=pushes();
        printf("OBS t_ms=%u us=%u frames=%d..%d samples=%u worst=%u",
               (unsigned)(start/1000),(unsigned)(t-start),before,after,n,worst);
        report("TW",&tw,t-start);
        report("AN",&an,t-start);
        puts("");
        fflush(stdout);
    }
    shmdt((void*)surface);
    return 0;
}
