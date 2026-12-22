#include "wire.h"

/* Fixed client object ids. Interface names and formats are checked before use. */
enum { D=1,R,S,C,H,W,SURF,XDG,TOP,POOL,BUF,FRAME,OUT,ST,PTR,KBD,INPUT };
enum { ALL_GLOBALS=(1u<<GLOBALS)-2, EVENT_WORDS=2+3+256 };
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

/* The keyboard keymap descriptor may accompany any byte of the stream. */
static int keyfd=-1;
static int event(int fd, word m[EVENT_WORDS]) {
    unsigned pos=0, bytes=8;
    while(pos<bytes) {
        control_t control={0};
        struct iovec vec={(char*)m+pos,bytes-pos};
        struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof(control.bytes)};
        int got=recvmsg(fd,&msg,0);
        REQUIRE(!(msg.msg_flags&MSG_CTRUNC));
        struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
        if(c) {
            REQUIRE(keyfd<0 && c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS &&
                    c->cmsg_len==CMSG_LEN(sizeof(int)));
            memcpy(&keyfd,CMSG_DATA(c),sizeof(int));
        }
        REQUIRE(got>0);
        pos+=got;
        if(pos==8) {
            bytes=m[1]>>16;
            REQUIRE(bytes>=8 && bytes<=EVENT_WORDS*4 && !(bytes%4));
        }
    }
    return bytes/4-2;
}

static int draw(int fd, unsigned which, unsigned width, unsigned height) {
    REQUIRE(width && width<=2048 && height && height<=2048);
    unsigned size=width*height*4;
    int mem=memfd_create("ewwayd",0);
    REQUIRE(mem>=0 && !ftruncate(mem,size));
    word *pixels=mmap(NULL,size,PROT_READ|PROT_WRITE,MAP_SHARED,mem,0);
    REQUIRE(pixels!=MAP_FAILED);
    static const word colors[][4]={
        {0xff18bad0,0xfffd8050,0xff6554ce,0xfffad254},
        {0xffe34289,0xff49c66e,0xff4d76fa,0xfff29d38},
        {0xff9942ee,0xff11bb88,0xffa07955,0xff77aadd},
    };
    const word *color=colors[which-1];
    for(unsigned y=0;y<height;y++)
        for(unsigned x=0;x<width;x++)
            pixels[y*width+x]=color[2*(y>=height/2)+(x>=width/2)];
    REQUIRE(!munmap(pixels,size));
    REQUIRE(!request(fd,H,0,(word[]){POOL,size},2,mem));
    close(mem);
    SEND(POOL,0,BUF,0,width,height,width*4,1);
    SEND(POOL,1);
    SEND(SURF,1,BUF,0,0);
    SEND(SURF,2,0,0,width,height);
    SEND(SURF,3,FRAME);
    SEND(SURF,6);
    return 0;
}

enum probe { NORMAL, EARLY_ATTACH, STALE_ACK, BAD_PONG };
static int set_title(int fd, unsigned which) {
    char title[]="Wayland client 1";
    title[sizeof(title)-2]='0'+which;
    word args[1+(sizeof(title)+3)/4]={sizeof(title)};
    memcpy(args+1,title,sizeof(title));
    return request(fd,TOP,2,args,sizeof(args)/4,-1);
}

static int session(unsigned which, enum probe probe) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    SEND(D,1,R);
    SEND(D,0,S);
    unsigned globals=0;
    word m[EVENT_WORDS];
    for(;;) {
        int n=event(fd,m);
        REQUIRE(n>=0 && !(m[1]&65535));
        if(m[0]==S && n==1) break;
        REQUIRE(m[0]==R && description_valid(m+2,n));
        globals|=1u<<m[2];
    }
    REQUIRE(globals==ALL_GLOBALS);
    if(!probe) klog("EWWAYD_SYNC_OK\n");
    const word ids[]={0,C,H,W,OUT,ST};
    for(unsigned i=1;i<(probe ? OUTPUT:GLOBALS);i++) {
        word args[16]={0};
        unsigned len=describe(args,i);
        args[len]=ids[i];
        REQUIRE(!request(fd,R,0,args,len+1,-1));
    }
    SEND(C,0,SURF);
    SEND(W,2,XDG,SURF);
    SEND(XDG,1,TOP);
    if(!probe) REQUIRE(!set_title(fd,which));
    if(which==2) {
        /* Keep the whole surface interactive except a 32x32 overlap probe.
         * Destroy the source region before commit to verify copy semantics. */
        SEND(C,1,INPUT);
        SEND(INPUT,1,0,0,2048,2048);
        SEND(INPUT,2,14,52,32,32);
        SEND(SURF,5,INPUT);
        SEND(INPUT,0);
    }
    SEND(SURF,6);
    unsigned width=320, height=200, drawn_w=0, drawn_h=0;
    int format=0, configured=0, pending=0, released=0, callback=0;
    int frame_free=1, pool_free=1, buffer_free=1, remap=0, pong=0;
    int keyboard=0, pointer=0, output=0, keymap=0, bound=0;
    for(;;) {
        int n=event(fd,m);
        REQUIRE(n>=0);
        unsigned op=m[1]&65535;
        if(m[0]==D && op==1 && n==1) {
            if(m[2]==FRAME) frame_free=1;
            if(m[2]==POOL) pool_free=1;
            if(m[2]==BUF) buffer_free=1;
        } else if(m[0]==W && !op && n==1) {
            if(probe!=BAD_PONG) SEND(W,3,m[2]);
            pong=m[2];
        } else if(m[0]==H && !op && n==1) format|=m[2]==1;
        else if(m[0]==OUT && !op && n>=8) output|=1;
        else if(m[0]==OUT && op==1 && n==4 && m[3] && m[4]) output|=2;
        else if(m[0]==ST && !op && n==1 && (m[2]&3)==3) {
            if(!bound) {
                SEND(ST,0,PTR);
                SEND(ST,1,KBD);
                bound=1;
            }
        } else if(m[0]==KBD && !op && n==2) {
            REQUIRE(m[2]==1 && m[3]>=10 && keyfd>=0);
            char *map=mmap(NULL,m[3],PROT_READ,MAP_SHARED,keyfd,0);
            REQUIRE(map!=MAP_FAILED && !memcmp(map,"xkb_keymap",10) && !map[m[3]-1]);
            REQUIRE(!munmap(map,m[3]));
            close(keyfd);
            keyfd=-1;
            keymap=1;
            klog("WL_KEYMAP %u\n",which);
        } else if(m[0]==KBD && op==1 && n>=3 && m[3]==SURF && m[4]==(word)(n-3)*4) {
            keyboard=1;
            klog("WL_FOCUS %u\n",which);
        } else if(m[0]==KBD && op==2 && n==2 && m[3]==SURF) {
            keyboard=0;
            klog("WL_BLUR %u\n",which);
        } else if(m[0]==KBD && op==4 && n==5) {
            klog("WL_MOD %u %u\n",which,m[3]);
        } else if(m[0]==KBD && op==3 && n==4) {
            REQUIRE(keyboard && keymap);
            klog("WL_KEY %u %u %u\n",which,m[4],m[5]);
            if(m[5] && m[4]==1 && which==2) {
                klog("WL_DISCONNECT 2\n");
                return 0; /* process exit, deliberately omit object destruction */
            }
            if(m[5] && m[4]==50 && which==1 && !remap) {
                SEND(SURF,1,0,0,0);
                SEND(SURF,6);
                REQUIRE(!set_title(fd,which));
                SEND(SURF,6);
                remap=1;
                drawn_w=drawn_h=0;
            }
        } else if(m[0]==PTR && !op && n==4 && m[3]==SURF) pointer=1;
        else if(m[0]==PTR && op==1 && n==2 && m[3]==SURF) pointer=0;
        else if(m[0]==PTR && op==2 && n==3) REQUIRE(pointer);
        else if(m[0]==PTR && op==3 && n==4) {
            REQUIRE(pointer);
            klog("WL_BUTTON %u %u %u\n",which,m[4],m[5]);
        } else if(m[0]==PTR && op==4 && n==3) {
            klog("WL_AXIS %u\n",which);
        } else if(m[0]==TOP && op==1 && !n) {
            klog("WL_CLOSE %u\n",which);
            close(fd);
            return 0;
        } else if(m[0]==TOP && !op && n>=3 && m[4]==(word)(n-3)*4) {
            if(m[2]) width=m[2];
            if(m[3]) height=m[3];
            configured=1;
        } else if(m[0]==XDG && !op && n==1 && configured && format && pong) {
            configured=0;
            if(probe==BAD_PONG) SEND(W,3,pong+1);
            else if(probe==EARLY_ATTACH) {
                int mem=memfd_create("early",0);
                REQUIRE(mem>=0 && !ftruncate(mem,4096));
                REQUIRE(!request(fd,H,0,(word[]){POOL,4096},2,mem));
                close(mem);
                SEND(POOL,0,BUF,0,32,32,128,1);
                SEND(SURF,1,BUF,0,0);
                /* A compositor may reject either attach or commit. */
                word commit[]={SURF,header(6,2)};
                int rc=send(fd,commit,sizeof(commit),0);
                REQUIRE(rc==8 || (rc<0 && errno==EPIPE));
            } else {
                SEND(XDG,4,m[2]);
                if(probe==STALE_ACK) SEND(XDG,4,m[2]);
            }
            if(probe) {
                REQUIRE(recv(fd,m,sizeof(m),0)==0);
                klog("WL_REJECTED %d\n",probe);
                close(fd);
                return 0;
            }
            REQUIRE(output==3 && bound);
            pending=1;
        } else if(m[0]==BUF && !op && !n && !buffer_free) {
            released=1;
            SEND(BUF,0);
        } else if(m[0]==FRAME && !op && n==1 && !frame_free) callback=1;
        else if(m[0]==SURF && op<=1 && n==1 && m[2]==OUT) continue;
        else REQUIRE(0);
        if(released && callback) {
            klog("EWWAYD_FRAME_OK %u %ux%u\n",which,drawn_w,drawn_h);
            if(remap==1) {
                remap=2;
                klog("WL_REMAP_OK\n");
            }
            callback=released=0;
        }
        if(pending && pool_free && frame_free && buffer_free) {
            pending=0;
            if(width!=drawn_w || height!=drawn_h) {
                REQUIRE(!draw(fd,which,width,height));
                drawn_w=width;
                drawn_h=height;
                frame_free=pool_free=buffer_free=0;
            } else SEND(SURF,6);
        }
    }
}

int demo_client(int argc, char **argv) {
    unsigned which=1;
    if(argc==3 && !strcmp(argv[2],"2")) which=2;
    else if(argc==3 && !strcmp(argv[2],"3")) which=3;
    else REQUIRE(argc==2);
    return session(which,NORMAL);
}

/* Synchronize after pool creation to prove the mapping itself succeeded.
 * The 32 x 32 XRGB image fits exactly at offset zero. Moving it by one
 * pixel puts the final four bytes beyond the pool. */
static int reject_overflow(void) {
    int fd=socket(AF_UNIX,SOCK_STREAM,0);
    REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    SEND(D,1,R);
    word args[16]={0}, m[EVENT_WORDS];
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
    REQUIRE(globals==ALL_GLOBALS && formats==3);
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
    REQUIRE(!session(1,EARLY_ATTACH));
    REQUIRE(!session(1,STALE_ACK));
    REQUIRE(!session(1,BAD_PONG));
    for(int i=0;i<3;i++) {
        int fd=socket(AF_UNIX,SOCK_STREAM,0);
        REQUIRE(fd>=0 && !connect(fd,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
        word m[EVENT_WORDS]={D,header(0,3),S};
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
