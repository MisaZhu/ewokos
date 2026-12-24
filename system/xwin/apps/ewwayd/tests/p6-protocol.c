/* One native socket, one shared pool, twelve roles and independent serials.
 * The test launcher is installed only in a disposable QEMU rootfs. */
#include "wire.h"
#include <ewoksys/proc.h>
#include <stdlib.h>
#include <fcntl.h>

enum { COUNT=12, W=256, H=192, STRIDE=W*H*4, D=1, R, C, WM_ID, SHM_ID, EXT, POOL_ID,
       SURF=100, XDG=200, TOP=300, BUF=400, FRAME=500 };
#define CHECK(e) do { if(!(e)) { klog("P6_PROTOCOL_FAIL line=%d errno=%d\n",__LINE__,errno); exit(1); } } while(0)
static int fd;
static word serial[COUNT],width[COUNT],height[COUNT],state[COUNT];
static unsigned frames;
#ifdef P14_SMART
enum { POS=600, POP };
static int placed,dismissed;
#endif

static void request(word id,word op,const word *args,unsigned n,int right) {
    word m[32]={id,header(op,n+2)};
    CHECK(n<=30);
    if(n) memcpy(m+2,args,n*4);
    struct iovec vec={m,(n+2)*4};
    struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1};
    control_t ctrl={0};
    if(right>=0) {
        msg.msg_control=ctrl.bytes;
        msg.msg_controllen=sizeof(ctrl.bytes);
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        c->cmsg_level=SOL_SOCKET;
        c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&right,sizeof(right));
    }
    CHECK(sendmsg(fd,&msg,0)==(int)vec.iov_len);
}
#define SEND(id,op,...) request(id,op,(word[]){__VA_ARGS__},sizeof((word[]){__VA_ARGS__})/4,-1)

static void bind_name(word name,word id) {
    word a[20]={0};
    unsigned n=describe(a,name);
    a[n]=id;
    request(R,0,a,n+1,-1);
}

static int event(void) {
    word m[128];
    unsigned used=0,bytes=8;
    while(used<bytes) {
        int got=recv(fd,(char*)m+used,bytes-used,0);
        if(!got && !used) return -1;
        CHECK(got>0);
        used+=got;
        if(used==8) {
            bytes=m[1]>>16;
            CHECK(bytes>=8 && !(bytes%4) && bytes<=sizeof(m));
        }
    }
    word id=m[0],op=m[1]&65535;
#ifdef P14_SMART
    if(id==POP) {
        if(!op) {
            CHECK(bytes==24 && m[2]==32 && m[3]==32 && m[4]==W && m[5]==H);
            placed++;
        } else {
            CHECK(op==1 && bytes==8);
            dismissed++;
        }
    }
#endif
    if(id==WM_ID) SEND(WM_ID,3,m[2]);
    if(id>=TOP && id<TOP+COUNT) {
        unsigned i=id-TOP;
        CHECK(!op && bytes>=20 && m[4]==bytes-20);
        width[i]=m[2];
        height[i]=m[3];
        state[i]=0;
        for(unsigned j=5;j<bytes/4;j++) if(m[j]<32) state[i]|=1u<<m[j];
    }
    if(id>=XDG && id<XDG+COUNT) {
        CHECK(!op && bytes==12 && m[2]);
        serial[id-XDG]=m[2];
    }
    if(id>=FRAME && id<FRAME+COUNT) frames|=1u<<(id-FRAME);
    return 0;
}

static void role(unsigned i) {
    SEND(C,0,SURF+i);
    SEND(WM_ID,2,XDG+i,SURF+i);
    SEND(XDG+i,1,TOP+i);
    if(i) SEND(TOP+i,1,TOP);
    SEND(SURF+i,6);
}

static void connect_server(void) {
    fd=socket(AF_UNIX,SOCK_STREAM,0);
    CHECK(fd>=0);
    int attempts=0;
    while(connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint))) {
        CHECK(++attempts<200);
        usleep(50000);
    }
    SEND(D,1,R);
    bind_name(COMPOSITOR,C);
    bind_name(WM,WM_ID);
    bind_name(SHM,SHM_ID);
    bind_name(EW_WINDOW,EXT);
}

static void frame(unsigned i,word buffer) {
    SEND(SURF+i,1,buffer,0,0);
    SEND(SURF+i,3,FRAME+i);
    SEND(SURF+i,6);
}

int main(void) {
#ifdef P14_SMART
    /* Only the disposable guest creates this file. Never overwrite an
     * existing preference even if the launcher is run independently. */
    char profile[]="DP1:3111\n";
    profile[4]='0'+P14_SMART;
    int cfg=open("/home/misa/.ewwayd-dpi-v1",O_WRONLY|O_CREAT|O_EXCL,0600);
    CHECK(cfg>=0 && write(cfg,profile,9)==9);
    close(cfg);
#endif
    int pid=fork();
    CHECK(pid>=0);
    if(!pid) return proc_exec("/apps/ewwayd/server native");
    connect_server();
    int mem=memfd_create("roles",0);
    CHECK(mem>=0 && !ftruncate(mem,COUNT*STRIDE));
    request(SHM_ID,0,(word[]){POOL_ID,COUNT*STRIDE},2,mem);
    close(mem);
#ifdef P14_SMART
    /* Map a family, move it as a unit via QMP, and use only the existing
     * session socket. Neither child should consume its own tile. */
    role(0);
    role(1);
    SEND(EXT,0,TOP+1,1);
    for(unsigned i=0;i<3;i++) SEND(POOL_ID,0,BUF+i,i*STRIDE,W,H,W*4,1);
    SEND(POOL_ID,1);
    while(!serial[1]) CHECK(!event());
    for(unsigned i=0;i<2;i++) {
        SEND(XDG+i,4,serial[i]);
        frame(i,BUF+i);
    }
    while(frames!=3 || !(state[1]&16)) CHECK(!event());
    klog("P14_PROTOCOL_MAPPED\n");
    while(!width[0]) CHECK(!event());
    CHECK(width[0]==2560 && height[0]>900 && !width[1] && !height[1]);
    CHECK(!event());
    SEND(XDG,4,serial[0]);
    SEND(WM_ID,1,POS);
    SEND(POS,1,W,H);
    SEND(POS,2,16,16,16,16);
    SEND(POS,3,8);
    SEND(POS,4,8);
    SEND(C,0,SURF+2);
    SEND(WM_ID,2,XDG+2,SURF+2);
    SEND(XDG+2,2,POP,XDG+1,POS);
    SEND(SURF+2,6);
    while(!serial[2]) CHECK(!event());
    CHECK(placed==1 && !dismissed);
    SEND(XDG+2,4,serial[2]);
    frame(2,BUF+2);
    while(!(frames&4)) CHECK(!event());
    klog("P14_PROTOCOL_POPUP\n");
    while(!dismissed || (state[1]&16)) CHECK(!event());
    CHECK(dismissed==1 && !(state[0]&16));
    klog("P14_PROTOCOL_HIDDEN\n");
    while(!(state[1]&16)) CHECK(!event());
    CHECK(!width[1] && !height[1] && !(state[0]&16));
    klog("P14_PROTOCOL_RESTORED\n");
    close(fd);
    for(;;) usleep(1000000);
#else
    for(unsigned i=0;i<COUNT;i++) {
        role(i);
        SEND(POOL_ID,0,BUF+i,i*STRIDE,W,H,W*4,1);
    }
    SEND(POOL_ID,1);
    while(!serial[COUNT-1]) CHECK(!event());
    for(int i=COUNT-1;i>=0;i--) {
        CHECK(serial[i]);
        SEND(XDG+i,4,serial[i]);
    }
    for(unsigned i=0;i<COUNT;i++) frame(i,BUF+i);
    while(frames!=(1u<<COUNT)-1) CHECK(!event());
    klog("P6_PROTOCOL_SHARED_OK\n");
    SEND(TOP,0);
    SEND(XDG,0);
    SEND(SURF,0);
    SEND(BUF,0);
    SEND(TOP+1,11,0);
    while(!(state[1]&4) || !width[1]) CHECK(!event());
    CHECK(!event());
    CHECK(width[1]==2560 && height[1]==1440);
    SEND(XDG+1,4,serial[1]);
    /* Keep the first pool alive. Combined mappings now exceed 16 MiB. */
    unsigned size=width[1]*height[1]*4;
    mem=memfd_create("fullscreen",0);
    CHECK(mem>=0 && !ftruncate(mem,size));
    request(SHM_ID,0,(word[]){POOL_ID,size},2,mem);
    close(mem);
    SEND(POOL_ID,0,BUF+COUNT,0,width[1],height[1],width[1]*4,1);
    SEND(POOL_ID,1);
    frames=0;
    frame(1,BUF+COUNT);
    while(!(frames&2)) CHECK(!event());
    klog("P6_PROTOCOL_FULLSCREEN_OK\n");
    SEND(TOP+1,12);
    while((state[1]&4) || !width[1]) CHECK(!event());
    CHECK(!event());
    CHECK(width[1]==W && height[1]==H);
    SEND(XDG+1,4,serial[1]);
    frames=0;
    frame(1,BUF+2);
    while(!(frames&2)) CHECK(!event());
    klog("P6_PROTOCOL_ORPHAN_OK\n");
    close(fd); /* Drop the remaining eleven windows in one disconnect. */
    usleep(250000);
    connect_server();
    memset(serial,0,sizeof(serial));
    role(0);
    role(1);
    while(!serial[1]) CHECK(!event());
    CHECK(serial[0] && serial[0]!=serial[1]);
    SEND(XDG+1,4,serial[0]);
    while(!event()) {}
    close(fd);
    klog("P6_PROTOCOL_BAD_ACK_REJECTED\n");
    for(;;) usleep(1000000);
#endif
}
