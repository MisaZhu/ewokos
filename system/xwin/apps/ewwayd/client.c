#include "wire.h"

/* Fixed client object ids. Interface names and formats are checked before use. */
enum { D=1,R,S,C,H,W,SURF,XDG,TOP,POOL,BUF,FRAME };
enum { WIDTH=320, HEIGHT=200, SIZE=WIDTH*HEIGHT*4 };
#define REQUIRE(e) do { if(!(e)) { klog("EWWAYD_CLIENT_FAIL line=%d errno=%d\n",__LINE__,errno); return -1; } } while(0)

static int request(int fd, word id, unsigned op, const word *a, unsigned n, int right) {
    word m[32]={id,header(op,n+2)};
    REQUIRE(n<=30);
    if(n) memcpy(m+2,a,n*4);
    unsigned bytes=(n+2)*4, pos=0;
    if(right>=0) {
        control_t control={0};
        struct iovec vec={m,bytes};
        struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof(control.bytes)};
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        REQUIRE(c);
        c->cmsg_level=SOL_SOCKET;
        c->cmsg_type=SCM_RIGHTS;
        c->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(c),&right,sizeof(right));
        int sent=sendmsg(fd,&msg,0);
        REQUIRE(sent>0);
        pos=sent; /* descriptor sent once, including on short write */
    }
    while(pos<bytes) {
        int sent=send(fd,(char*)m+pos,bytes-pos,0);
        REQUIRE(sent>0);
        pos+=sent;
    }
    return 0;
}

#define SEND(id,op,...) REQUIRE(!request(fd,id,op,(word[]){__VA_ARGS__},sizeof((word[]){__VA_ARGS__})/4,-1))

static int event(int fd, word m[32]) {
    unsigned pos=0, bytes=8;
    while(pos<bytes) {
        int got=recv(fd,(char*)m+pos,bytes-pos,0);
        REQUIRE(got>0);
        pos+=got;
        if(pos==8) {
            bytes=m[1]>>16;
            REQUIRE(bytes>=8 && bytes<=128 && !(bytes%4));
        }
    }
    return bytes/4-2;
}

static int draw(int fd) {
    int mem=memfd_create("ewwayd",0);
    REQUIRE(mem>=0 && !ftruncate(mem,SIZE));
    word *pixels=mmap(NULL,SIZE,PROT_READ|PROT_WRITE,MAP_SHARED,mem,0);
    REQUIRE(pixels!=MAP_FAILED);
    const word color[]={0xff18bad0,0xfffd8050,0xff6554ce,0xfffad254};
    for(unsigned y=0;y<HEIGHT;y++)
        for(unsigned x=0;x<WIDTH;x++)
            pixels[y*WIDTH+x]=color[2*(y>=HEIGHT/2)+(x>=WIDTH/2)];
    REQUIRE(!munmap(pixels,SIZE));
    REQUIRE(!request(fd,H,0,(word[]){POOL,SIZE},2,mem));
    close(mem);
    SEND(POOL,0,BUF,0,WIDTH,HEIGHT,WIDTH*4,1);
    SEND(POOL,1);
    SEND(SURF,1,BUF,0,0);
    SEND(SURF,2,0,0,WIDTH,HEIGHT);
    SEND(SURF,3,FRAME);
    SEND(SURF,6);
    return 0;
}

int demo_client(void) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    SEND(D,1,R);
    SEND(D,0,S);
    unsigned globals=0;
    word m[32];
    for(;;) {
        int n=event(fd,m);
        REQUIRE(n>=0 && !(m[1]&65535));
        if(m[0]==S && n==1) break;
        REQUIRE(m[0]==R && description_valid(m+2,n));
        globals|=1u<<m[2];
    }
    REQUIRE(globals==14);
    klog("EWWAYD_SYNC_OK\n");
    const word ids[]={0,C,H,W};
    for(unsigned i=1;i<GLOBALS;i++) {
        word args[16]={0};
        unsigned len=describe(args,i);
        args[len]=ids[i];
        REQUIRE(!request(fd,R,0,args,len+1,-1));
    }
    SEND(C,0,SURF);
    SEND(W,2,XDG,SURF);
    SEND(XDG,1,TOP);
    SEND(SURF,6);
    int format=0, configured=0, attached=0, released=0, callback=0;
    while(!released || !callback) {
        int n=event(fd,m);
        REQUIRE(n>=0);
        unsigned op=m[1]&65535;
        if(m[0]==D && op==1 && n==1) continue;
        REQUIRE(!op);
        if(m[0]==H && n==1) format|=m[2]==1;
        else if(m[0]==TOP && n==3 && !m[4]) configured=1;
        else if(m[0]==XDG && n==1 && configured && format && !attached) {
            SEND(XDG,4,m[2]);
            REQUIRE(!draw(fd));
            attached=1;
        }
        else if(m[0]==BUF && !n && attached) released=1;
        else if(m[0]==FRAME && n==1 && attached) callback=1;
        else REQUIRE(0);
    }
    SEND(BUF,0);
    klog("EWWAYD_FRAME_OK\n");
    /* Hold the surface until the compositor closes the connection. */
    while(recv(fd,m,sizeof(m),0)>0) {}
    close(fd);
    return 0;
}

/* Synchronize after pool creation to prove the mapping itself succeeded.
 * The 32 x 32 XRGB image fits exactly at offset zero. Moving it by one
 * pixel puts the final four bytes beyond the pool. */
static int reject_overflow(void) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    SEND(D,1,R);
    word args[16]={0}, m[32];
    unsigned len=describe(args,SHM);
    args[len]=H;
    REQUIRE(!request(fd,R,0,args,len+1,-1));
    int mem=memfd_create("bounds",0);
    REQUIRE(mem>=0 && !ftruncate(mem,4096));
    REQUIRE(!request(fd,H,0,(word[]){POOL,4096},2,mem));
    close(mem);
    SEND(D,0,S);
    unsigned globals=0, formats=0;
    for(;;) {
        int n=event(fd,m);
        REQUIRE(n>=0 && !(m[1]&65535));
        if(m[0]==S && n==1) break;
        if(m[0]==R && description_valid(m+2,n)) globals|=1u<<m[2];
        else if(m[0]==H && n==1 && m[2]<2) formats|=1u<<m[2];
        else REQUIRE(0);
    }
    REQUIRE(globals==14 && formats==3);
    REQUIRE(event(fd,m)==1 && m[0]==D && (m[1]&65535)==1 && m[2]==S);
    SEND(POOL,0,BUF,4,32,32,128,1);
    REQUIRE(recv(fd,m,sizeof(m),0)==0);
    close(fd);
    return 0;
}

/* An invalid header must elicit a disconnect. EOF in a partial request must
 * drop the buffered prefix. A subsequent fragmented sync must still work. */
int negative_client(void) {
    REQUIRE(!reject_overflow());
    for(int i=0;i<3;i++) {
        int fd=socket(AF_UNIX,SOCK_STREAM,0);
        REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
        word m[32]={D,header(0,3),S};
        if(i==0) m[1]=7u<<16;
        REQUIRE(send(fd,m,5,0)==5);
        if(i==1) REQUIRE(!shutdown(fd,SHUT_WR));
        else {
            unsigned tail=i==0 ? 3:7;
            REQUIRE(send(fd,(char*)m+5,tail,0)==(int)tail);
        }
        if(i<2) REQUIRE(recv(fd,m,sizeof(m),0)==0);
        else REQUIRE(event(fd,m)==1 && m[0]==S && !(m[1]&65535));
        close(fd);
    }
    klog("EWWAYD_NEGATIVE_OK\n");
    return 0;
}
