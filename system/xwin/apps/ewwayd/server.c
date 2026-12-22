#include "wire.h"
#include <ewoksys/kernel_tic.h>
#include <x/xwin.h>
#include <fcntl.h>
#include <stdlib.h>

/* P0/P1: a single connection, one surface, one pool and one buffer.
 * Reject unsupported messages rather than guessing their argument layout. */
enum { DISPLAY=GLOBALS, REGISTRY, SURFACE, XDG, TOP, POOL, BUFFER, FRAME, SYNC, KINDS };
enum { MAX_SIDE=1024, MAX_POOL=4*1024*1024, SERIAL=1 };
typedef struct {
    int fd, received;
    word id[KINDS];
    word input[1024], output[1024];
    unsigned used, queued;
    unsigned char *pool;
    unsigned size, offset, width, height, stride;
    int configured, acknowledged, attached, dirty, callback;
    word *pixels;
    unsigned w,h;
} peer_t;
static peer_t peer;
static int listener;

#define CHECK(e) do { if(!(e)) { klog("EWWAYD_REJECT line=%d errno=%d\n",__LINE__,errno); return -1; } } while(0)
static int create(peer_t *p, unsigned kind, word id) {
    CHECK(id && id<0xff000000 && !p->id[kind]);
    for(unsigned i=1;i<KINDS;i++) CHECK(p->id[i]!=id);
    p->id[kind]=id;
    return 0;
}

static int queue(peer_t *p, word id, unsigned op, const word *a, unsigned n) {
    unsigned bytes=(n+2)*4;
    CHECK(p->queued+bytes<=sizeof(p->output));
    /* A previous send may have consumed an unaligned number of bytes. */
    unsigned char *dst=(unsigned char*)p->output+p->queued;
    word prefix[]={id,header(op,n+2)};
    memcpy(dst,prefix,sizeof(prefix));
    if(n) memcpy(dst+sizeof(prefix),a,n*4);
    p->queued+=bytes;
    return 0;
}

#define EVENT(id,op,...) CHECK(!queue(p,id,op,(word[]){__VA_ARGS__},sizeof((word[]){__VA_ARGS__})/4))

static int remove_id(peer_t *p, unsigned kind) {
    EVENT(1,1,p->id[kind]);
    p->id[kind]=0;
    return 0;
}
static int done(peer_t *p, unsigned kind, word data) {
    EVENT(p->id[kind],0,data);
    return remove_id(p,kind);
}
static void drop_pool(peer_t *p) {
    if(p->pool && !p->id[BUFFER] && !p->id[POOL]) {
        munmap(p->pool,p->size);
        p->pool=NULL;
    }
}

static int commit(peer_t *p) {
    CHECK(p->id[TOP]);
    if(!p->configured) {
        CHECK(!p->attached);
        EVENT(p->id[TOP],0,0,0,0); /* client chooses size, empty states array */
        EVENT(p->id[XDG],0,SERIAL);
        p->configured=1;
    }
    if(p->attached) {
        CHECK(p->acknowledged && p->id[BUFFER]);
        word *copy=malloc(p->width*p->height*4);
        CHECK(copy);
        for(unsigned y=0;y<p->height;y++)
            memcpy(copy+y*p->width,p->pool+p->offset+y*p->stride,p->width*4);
        free(p->pixels);
        p->pixels=copy;
        p->w=p->width;
        p->h=p->height;
        /* Flatten premultiplied ARGB onto black. Both formats now opaque. */
        for(unsigned i=0;i<p->w*p->h;i++) copy[i]|=0xff000000u;
        p->attached=0;
        CHECK(!queue(p,p->id[BUFFER],0,NULL,0));
        p->dirty=1;
    }
    if(p->id[FRAME] && p->pixels) p->callback=1;
    return 0;
}

static int dispatch(peer_t *p, word id, unsigned op, const word *a, unsigned n) {
    unsigned k;
    CHECK(id);
    for(k=1;k<KINDS && p->id[k]!=id;k++) {}
    switch(k) {
    case DISPLAY:
        CHECK(n==1);
        if(op==0) {
            CHECK(!create(p,SYNC,a[0]));
            return done(p,SYNC,0);
        }
        CHECK(op==1 && !create(p,REGISTRY,a[0]));
        for(unsigned i=1;i<GLOBALS;i++) {
            word desc[16]={0};
            unsigned len=describe(desc,i);
            CHECK(!queue(p,a[0],0,desc,len));
        }
        return 0;
    case REGISTRY:
        CHECK(op==0 && n && description_valid(a,n-1));
        CHECK(!create(p,a[0],a[n-1]));
        if(a[0]==SHM) {
            EVENT(p->id[SHM],0,0);
            EVENT(p->id[SHM],0,1);
        }
        return 0;
    case COMPOSITOR:
        CHECK(op==0 && n==1);
        return create(p,SURFACE,a[0]);
    case WM:
        CHECK(op==2 && n==2 && a[1] && a[1]==p->id[SURFACE]);
        return create(p,XDG,a[0]);
    case XDG:
        if(op==1 && n==1) return create(p,TOP,a[0]);
        CHECK(op==4 && n==1 && a[0]==SERIAL && p->configured && !p->acknowledged);
        p->acknowledged=1;
        return 0;
    case SHM:
        CHECK(op==0 && n==2 && p->received>=0 && !p->pool && a[1] && a[1]<=MAX_POOL);
        CHECK(!create(p,POOL,a[0]));
        p->size=a[1];
        p->pool=mmap(NULL,p->size,PROT_READ,MAP_SHARED,p->received,0);
        close(p->received);
        p->received=-1;
        if(p->pool==MAP_FAILED) {
            p->pool=NULL;
            return -1;
        }
        return 0;
    case POOL:
        if(op==1 && !n) {
            CHECK(!remove_id(p,POOL));
            drop_pool(p);
            return 0;
        }
        CHECK(op==0 && n==6 && a[2] && a[2]<=MAX_SIDE && a[3] && a[3]<=MAX_SIDE);
        CHECK(a[4]>=4*a[2] && a[4]<=MAX_POOL && a[5]<=1);
        CHECK((uint64_t)a[1]+(uint64_t)(a[3]-1)*a[4]+a[2]*4<=p->size);
        CHECK(!create(p,BUFFER,a[0]));
        p->offset=a[1]; p->width=a[2]; p->height=a[3]; p->stride=a[4];
        return 0;
    case BUFFER:
        CHECK(!op && !n && !p->attached && !remove_id(p,BUFFER));
        drop_pool(p);
        return 0;
    case SURFACE:
        if(op==1 && n==3) {
            CHECK(p->acknowledged && a[0] && a[0]==p->id[BUFFER] && !a[1] && !a[2]);
            p->attached=1;
            return 0;
        }
        if(op==2 && n==4) return 0; /* damage: always repaint the entire surface */
        if(op==3 && n==1) return create(p,FRAME,a[0]);
        if(op==6 && !n) return commit(p);
    }
    return -1;
}

static int receive(peer_t *p) {
    control_t control={0};
    struct iovec vec={(char*)p->input+p->used,sizeof(p->input)-p->used};
    struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=control.bytes,
                       .msg_controllen=sizeof(control.bytes)};
    int got=recvmsg(p->fd,&msg,MSG_DONTWAIT);
    if(got<0 && errno==EAGAIN) return 0;
    if(got<=0) return -1;
    struct cmsghdr *c=CMSG_FIRSTHDR(&msg);
    if(c) {
        CHECK(c->cmsg_level==SOL_SOCKET && c->cmsg_type==SCM_RIGHTS && c->cmsg_len==CMSG_LEN(sizeof(int)));
        int fd;
        memcpy(&fd,CMSG_DATA(c),sizeof(fd));
        if(p->received>=0) { close(fd); return -1; }
        p->received=fd;
    }
    CHECK(!(msg.msg_flags&MSG_CTRUNC));
    p->used+=got;
    while(p->used>=8) {
        unsigned bytes=p->input[1]>>16;
        CHECK(bytes>=8 && bytes<=sizeof(p->input) && !(bytes%4));
        if(p->used<bytes) break;
        CHECK(!dispatch(p,p->input[0],p->input[1]&65535,p->input+2,bytes/4-2));
        p->used-=bytes;
        memmove(p->input,(char*)p->input+bytes,p->used);
    }
    return 0;
}

static int flush(peer_t *p) {
    if(!p->queued) return 0;
    int n=send(p->fd,p->output,p->queued,MSG_DONTWAIT);
    if(n<0 && errno==EAGAIN) return 0;
    if(n<=0) return -1;
    p->queued-=n;
    memmove(p->output,(char*)p->output+n,p->queued);
    return 0;
}

static void paint(xwin_t *w, graph_t *g) {
    graph_clear(g,0xff162435);
    if(!peer.pixels || g->w<=0 || g->h<=0) return;
    unsigned width=peer.w<(unsigned)g->w ? peer.w:(unsigned)g->w;
    unsigned height=peer.h<(unsigned)g->h ? peer.h:(unsigned)g->h;
    unsigned left=(g->w-width)/2, top=(g->h-height)/2;
    for(unsigned y=0;y<height;y++)
        memcpy(g->buffer+(top+y)*g->w+left,peer.pixels+y*peer.w,width*4);
}

static void disconnect_peer(void) {
    if(peer.received>=0) close(peer.received);
    if(peer.fd>=0) close(peer.fd);
    if(peer.pool) munmap(peer.pool,peer.size);
    free(peer.pixels);
    peer=(peer_t){.fd=-1,.received=-1};
}

static void iterate(void *data) {
    xwin_t *w=data;
    if(peer.fd<0) {
        peer.fd=accept(listener,NULL,NULL);
        peer.id[DISPLAY]=1;
    }
    if(peer.fd>=0) {
        int failed=receive(&peer);
        if(!failed && (peer.dirty || peer.callback)) {
            xwin_repaint(w);
            peer.dirty=0;
            if(peer.callback) failed=done(&peer,FRAME,kernel_tic_ms(0));
            peer.callback=0;
        }
        if(failed || flush(&peer)) {
            disconnect_peer();
            xwin_repaint(w);
        }
    }
    x_wait_event_timeout(w->x,8000);
}

int main(int argc, char **argv) {
    if(argc==2 && !strcmp(argv[1],"negative")) return negative_client();
    if(argc==2 && !strcmp(argv[1],"client")) return demo_client();
    listener=socket(AF_UNIX,SOCK_STREAM,0);
    CHECK(listener>=0 && !bind(listener,(const struct sockaddr*)&endpoint,sizeof(endpoint)));
    CHECK(!listen(listener,1) && !fcntl(listener,F_SETFL,O_NONBLOCK));
    peer.fd=peer.received=-1;
    x_t x;
    x_init(&x,NULL);
    xwin_t *w=xwin_open(&x,-1,80,80,384,264,"Wayland",XWIN_STYLE_NORMAL);
    CHECK(w && w->xinfo && w->fd>0);
    w->on_repaint=paint;
    x.on_loop=iterate;
    CHECK(xwin_set_visible(w,true)>=0);
    klog("EWWAYD_READY\n");
    int result=x_run(&x,w);
    disconnect_peer();
    close(listener);
    xwin_close(w); /* idempotent if XEVT_WIN_CLOSE already ran */
    xwin_destroy(w);
    return result;
}
