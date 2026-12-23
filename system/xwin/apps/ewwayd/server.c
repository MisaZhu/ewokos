#include "state.h"
#include "native.h"
#include "shell.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vdevice.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <stdlib.h>

connection_t clients[CLIENTS];
static int listener;
static int activity;
static uint64_t next_frame;
#ifdef EW_P5_TRACE
unsigned frame_copies,frame_allocs,frame_loops,frame_idle;
#endif
int native_mode, gk_mode;

#define CHECK(e) do { if(!(e)) { klog("EWWAYD_REJECT line=%d errno=%d\n",__LINE__,errno); return -1; } } while(0)
#define EVENT(id,op,...) CHECK(!queue(p,id,op,(word[]){__VA_ARGS__},sizeof((word[]){__VA_ARGS__})/4))

word next_serial(void) {
    static word serial;
    if(++serial==0) ++serial;
    return serial;
}

/* Fixed-size tables bound the work done for untrusted object ids. */
static unsigned lookup(peer_t *p,word id,unsigned *slot) {
    if(!id) return 0;
    connection_t *c=p->conn;
    for(unsigned i=0;i<8;i++) if(c->offers[i]==id) return DATA_OFFER;
    for(unsigned i=1;i<KINDS;i++) if(p->id[i]==id) return i;
    for(unsigned i=0;i<POOLS;i++) if(c->pools[i].id==id) { *slot=i; return POOL; }
    for(unsigned i=0;i<BUFFERS;i++) if(c->buffers[i].id==id) { *slot=i; return BUFFER; }
    for(unsigned i=0;i<REGIONS;i++) if(c->regions[i].id==id) { *slot=i; return REGION; }
    for(unsigned i=0;i<CALLBACKS;i++) if(c->frames[i].id==id) { *slot=i; return FRAME; }
    return 0;
}

static int available(peer_t *p,word id) {
    unsigned unused;
    return id && id<0xff000000 && !lookup(p,id,&unused);
}

int create(peer_t *p,unsigned kind,word id) {
    CHECK(available(p,id) && !p->id[kind]);
    p->id[kind]=id;
    return 0;
}

int queue(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    unsigned bytes=(n+2)*4;
    if(!id || p->failed || n>1024 || c->queued+bytes>sizeof(c->output)) {
        p->failed=1;
        return -1;
    }
    if((id==p->id[KEYBOARD] || id==p->id[POINTER]) && op==3 && n==4 && a[3])
        c->selection_serial=a[0];
    unsigned char *dst=(unsigned char*)c->output+c->queued;
    word prefix[]={id,header(op,n+2)};
    memcpy(dst,prefix,sizeof(prefix));
    if(n) memcpy(dst+sizeof(prefix),a,n*4);
    c->queued+=bytes;
    return 0;
}

int queue_fd(peer_t *p,word id,unsigned op,const word *a,unsigned n,int fd) {
    connection_t *c=p->conn;
    unsigned pos=c->queued;
    if(fd<0 || c->nfd>=OUTPUT_FDS || queue(p,id,op,a,n)) {
        if(fd>=0) close(fd);
        p->failed=1;
        return -1;
    }
    c->outgoing[c->nfd].fd=fd;
    c->outgoing[c->nfd++].offset=pos;
    return 0;
}

int remove_id(peer_t *p,word *id) {
    EVENT(1,1,*id);
    *id=0;
    return 0;
}

static int done(peer_t *p,word *id,word data) {
    EVENT(*id,0,data);
    return remove_id(p,id);
}

static void detach_pool(pool_t *pool) {
#ifdef EWWAYD_LEGACY
    shmdt(pool->data);
#else
    munmap(pool->data,pool->size);
#endif
}

static void drop_pool(pool_t *pool) {
    if(!pool->id && !pool->refs) {
        detach_pool(pool);
        *pool=(pool_t){0};
    }
}

static int make_pool(peer_t *p,word id,unsigned size) {
    connection_t *c=p->conn;
    CHECK(available(p,id) && size && size<=MAX_POOL);
    pool_t *pool=NULL;
    unsigned total=size;
    for(unsigned i=0;i<POOLS;i++) {
        if(!c->pools[i].data) pool=&c->pools[i];
        total+=c->pools[i].size;
    }
    CHECK(pool && total<=MAX_POOL && session_pool(size));
#ifdef EWWAYD_LEGACY
    /* Old shmget ignores size on lookup and has no IPC_STAT. Never accept a
     * client-supplied segment. Allocate, attach and retain our own mapping
     * until the pool and all its buffers have been destroyed. */
    static unsigned serial;
    int sid=-1;
    for(unsigned i=0;i<32 && sid<0;i++) {
        key_t key=(key_t)(0x57000000u|((++serial)&0xffffff));
        sid=shmget(key,size,IPC_CREAT|IPC_EXCL|0600);
    }
    CHECK(sid>=0);
    void *data=shmat(sid,NULL,0);
    if(data==(void*)-1) {
        shmctl(sid,IPC_RMID,NULL);
        return -1;
    }
    memset(data,0,size);
    *pool=(pool_t){id,data,size,0};
    EVENT(id,0,sid,size);
#else
    CHECK(c->received>=0);
    void *data=mmap(NULL,size,PROT_READ,MAP_SHARED,c->received,0);
    close(c->received);
    c->received=-1;
    CHECK(data!=MAP_FAILED);
    *pool=(pool_t){id,data,size,0};
#endif
    session_trace("map",c);
    return 0;
}

static int make_buffer(peer_t *p,pool_t *pool,const word *a) {
    CHECK(available(p,a[0]) && a[2] && a[2]<=MAX_SIDE && a[3] && a[3]<=MAX_SIDE);
    CHECK(a[4]>=4*a[2] && a[4]<=MAX_POOL && a[5]<=1);
    CHECK((uint64_t)a[1]+(uint64_t)(a[3]-1)*a[4]+a[2]*4<=pool->size);
    for(unsigned i=0;i<BUFFERS;i++) if(!p->conn->buffers[i].id) {
        p->conn->buffers[i]=(buffer_t){a[0],pool,a[1],a[2],a[3],a[4],a[5]};
        pool->refs++;
        return 0;
    }
    return -1;
}

static unsigned global_limit(void) {
#ifdef EWWAYD_LEGACY
    return DATA_MANAGER; /* EW_TEXT is the last global, no descriptor transfer. */
#else
    if(!native_mode) return GLOBALS;
    int count=native_count();
    return EXTRA_OUTPUT+(count>8 ? 7:count>1 ? count-1:0);
#endif
}

static void output_rect(unsigned kind,int *x,int *y,int *w,int *h) {
    *x=*y=0;
    *w=desktop_w; *h=desktop_h;
#ifndef EWWAYD_LEGACY
    if(native_mode) native_output(kind==OUTPUT ? 0:1+kind-EXTRA_OUTPUT,x,y,w,h);
#endif
}

static int output_mode(peer_t *p,unsigned kind) {
    int x,y,w,h;
    output_rect(kind,&x,&y,&w,&h);
    EVENT(p->id[kind],1,3,w,h,60000);
    return 0;
}

/* Track independent enter/leave sets across output seams. */
int update_outputs(peer_t *p,word surface,int *entered,int u,int v,int width,int height) {
    for(unsigned kind=OUTPUT;kind<global_limit();kind++) {
        if(kind!=OUTPUT && kind<EXTRA_OUTPUT) continue;
        if(!p->id[kind]) continue;
        int x,y,w,h;
        output_rect(kind,&x,&y,&w,&h);
        int visible=width && height && u<x+w && v<y+h && u+width>x && v+height>y;
        int mask=1<<kind;
        if(visible!=!!(*entered&mask)) {
            EVENT(surface,visible ? 0:1,p->id[kind]);
            *entered^=mask;
        }
    }
    return 0;
}

static int enter_output(peer_t *p) {
    connection_t *c=p->conn;
    CHECK(!update_outputs(p,p->id[SURFACE],&c->entered,p->x,p->y,p->w,p->h));
    popup_t *m=&c->popup;
    if(m->pixels) return update_outputs(p,p->id[POP_SURFACE],&m->entered,p->x+m->x,p->y+m->y,m->w,m->h);
    return 0;
}

static int bind_global(peer_t *p,unsigned kind,word id) {
    CHECK(kind<global_limit() && !create(p,kind,id));
    if(kind==SHM) {
        EVENT(id,0,0);
        EVENT(id,0,1);
    } else if(kind==WM) {
        p->conn->ping=next_serial();
        EVENT(id,0,p->conn->ping);
    } else if(kind==OUTPUT || kind>=EXTRA_OUTPUT) {
        word geometry[12]={0,0,169,116,0,7,0,0,5,0,0,0};
        memcpy(geometry+6,"EwokOS",7);
        int x,y,w,h;
        output_rect(kind,&x,&y,&w,&h);
        geometry[0]=x; geometry[1]=y;
        memcpy(geometry+9,native_mode ? "EwFB":"XWin",5);
        CHECK(!queue(p,id,0,geometry,12) && !output_mode(p,kind));
        return enter_output(p);
    } else if(kind==SEAT) return input_bind(p);
    return 0;
}

void configure(peer_t *p,int w,int h,int resizing) {
    connection_t *c=p->conn;
    if(c->outstanding>=CONFIGS) { p->failed=1; return; }
    word args[5]={w,h,0};
    unsigned n=3;
    if(resizing) args[n++]=3;
    if(p==focus) args[n++]=4;
    args[2]=(n-3)*4;
    word serial=next_serial();
    c->configs[c->outstanding++]=serial;
    queue(p,p->id[TOP],0,args,n);
    queue(p,p->id[XDG],0,&serial,1);
    c->configured=1;
}

static int ack(peer_t *p,word serial) {
    connection_t *c=p->conn;
    for(unsigned i=0;i<c->outstanding;i++) if(c->configs[i]==serial) {
        c->outstanding-=i+1;
        memmove(c->configs,c->configs+i+1,c->outstanding*sizeof(word));
        c->acknowledged=1;
        return 0;
    }
    return -1;
}

static int unmap_surface(peer_t *p) {
    connection_t *c=p->conn;
    CHECK(!update_outputs(p,p->id[SURFACE],&c->entered,0,0,0,0));
    popup_clear(p);
    scene_unmap(p);
    c->entered=c->configured=c->acknowledged=c->outstanding=0;
    c->min_w=c->min_h=c->max_w=c->max_h=0;
    c->next_min_w=c->next_min_h=c->next_max_w=c->next_max_h=0;
    c->title[0]=0;
    c->app=c->app_pid=c->app_uuid=c->start_id=0;
    c->handshake=kernel_tic_ms(0)+15000;
    return 0;
}

static int commit(peer_t *p) {
    connection_t *c=p->conn;
    CHECK(p->id[TOP]);
    /* Clients can replace both constraints in either order within a commit.
     * Zero is the protocol's unconstrained value on each individual axis. */
    CHECK(!c->next_max_w || c->next_min_w<=c->next_max_w);
    CHECK(!c->next_max_h || c->next_min_h<=c->next_max_h);
    c->min_w=c->next_min_w; c->min_h=c->next_min_h;
    c->max_w=c->next_max_w; c->max_h=c->next_max_h;
    if(c->input_changed) {
        c->input_region=c->pending_input;
        c->input_changed=0;
    }
    for(unsigned i=0;i<CALLBACKS;i++)
        if(c->frames[i].id) c->frames[i].committed=1;
    buffer_t *b=c->pending;
    if(!c->configured) {
        CHECK(!b);
        configure(p,0,0,0);
    }
    if(!c->attached) { c->damage=(damage_t){0}; return 0; }
    c->attached=0;
    c->pending=NULL;
    if(!b) { c->damage=(damage_t){0}; return c->pixels ? unmap_surface(p):0; }
    CHECK(c->acknowledged);
    int first=!c->pixels;
    int resize=first || p->w!=b->w || p->h!=b->h;
    if(resize) {
        unsigned bytes=b->w*b->h*4;
        CHECK(session_budget(c,bytes,0));
        word *copy=malloc(bytes);
        CHECK(copy);
        if(!first) scene_damage_window(p);
        free(c->pixels);
        c->pixels=copy;
        p->w=b->w; p->h=b->h;
#ifdef EW_P5_TRACE
        frame_allocs++;
        session_trace("snapshot",c);
#endif
    }
    /* A recycled buffer object can refer to a different pool. Destroy
     * clears snapshot_source before its slot becomes reusable. */
    if(resize || c->snapshot_source!=b || !c->damage.n) c->damage.full=1;
#ifdef EW_P5_FULL
    c->damage.full=1;
#endif
    int visible=resize || !scene_occluded(p);
    damage_expand(&c->damage,b->w,b->h);
    for(unsigned i=0;i<c->damage.n;i++) {
        grect_t r=intersection(c->damage.rect[i],(grect_t){0,0,b->w,b->h});
        for(int y=r.y;y<r.y+r.h;y++) {
            word *dst=c->pixels+y*b->w+r.x;
            memcpy(dst,b->pool->data+b->offset+y*b->stride+r.x*4,r.w*4);
            if(b->format) for(int x=0;x<r.w;x++) dst[x]|=0xff000000u;
        }
#ifdef EW_P5_TRACE
        frame_copies+=r.w*r.h*4;
#endif
        if(!resize && visible && r.w) {
            r.x+=p->x;
            r.y+=p->y;
            scene_damage(r);
        }
    }
    c->damage=(damage_t){0};
    c->snapshot_source=b;
    c->opaque=b->format==1;
    CHECK(!queue(p,b->id,0,NULL,0));
    c->handshake=0;
    if(first) scene_map(p);
    else if(resize) {
        scene_constrain(p);
        scene_damage_window(p);
    }
    CHECK(!enter_output(p));
    return 0;
}

static int surface_request(peer_t *p,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    unsigned slot=0;
    switch(op) {
    case 0:
        CHECK(!n && !p->id[XDG]);
        for(unsigned i=0;i<CALLBACKS;i++)
            if(c->frames[i].id) CHECK(!remove_id(p,&c->frames[i].id));
        c->input_region=(region_t){0};
        c->assigned=c->attached=c->input_changed=0;
        c->damage=(damage_t){0};
        c->pending=NULL;
        return remove_id(p,&p->id[SURFACE]);
    case 1:
        CHECK(n==3 && !a[1] && !a[2]);
        CHECK(!a[0] || lookup(p,a[0],&slot)==BUFFER);
        c->pending=a[0] ? &c->buffers[slot]:NULL;
        c->attached=1;
        return 0;
    case 2:
        CHECK(n==4);
        damage_add(&c->damage,(grect_t){a[0],a[1],a[2],a[3]},MAX_SIDE,MAX_SIDE);
        return 0;
    case 3:
        CHECK(n==1 && available(p,a[0]));
        for(unsigned i=0;i<CALLBACKS;i++) if(!c->frames[i].id) {
            c->frames[i]=(callback_t){a[0],0};
            return 0;
        }
        return -1;
    case 4: /* Opaque region is an optional optimization hint. */
    case 5:
        CHECK(n==1 && (!a[0] || lookup(p,a[0],&slot)==REGION));
        if(op==5) {
            c->pending_input=a[0] ? c->regions[slot]:(region_t){0};
            c->input_changed=1;
        }
        return 0;
    case 6:
        CHECK(!n);
        return commit(p);
    }
    return -1;
}

static int top_request(peer_t *p,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    switch(op) {
    case 0:
        CHECK(!n && !unmap_surface(p));
        return remove_id(p,&p->id[TOP]);
    case 1:
        CHECK(n==1 && !a[0]);
        return 0;
    case 2:
    case 3: {
        CHECK(n>1 && a[0] && a[0]<=4*(n-1) && padded_words(a[0])==n-1);
        const char *s=(const char*)(a+1);
        CHECK(!s[a[0]-1] && strlen(s)==a[0]-1);
        if(op==3 && shell_enabled()) return shell_identify(p,s);
        if(op==2) {
            /* Limit the caption to printable ASCII until the font renderer
             * handles malformed and truncated UTF-8 reliably. */
            unsigned i=0;
            for(;i<sizeof(c->title)-1 && s[i];i++)
                c->title[i]=(s[i]>=32 && s[i]<=126) ? s[i]:'?';
            c->title[i]=0;
            redraw=1;
        }
        return 0;
    }
    case 5:
    case 6:
        CHECK(n==(op==5 ? 2u:3u) && a[0] && a[0]==p->id[SEAT]);
        if(p==focus && a[1] && p->press_serial==a[1] && (op==5 || a[2]==10))
            scene_interactive(p,op==6);
        return 0;
    case 7:
    case 8:
        CHECK(n==2 && a[0]<=MAX_SIDE && a[1]<=MAX_SIDE);
        if(op==7) { c->next_max_w=a[0]; c->next_max_h=a[1]; }
        else { c->next_min_w=a[0]; c->next_min_h=a[1]; }
        return 0;
    case 9: case 10: case 11: case 12:
        CHECK(n==(op==11 ? 1u:0u));
        /* Policy declines maximization/fullscreen and echoes current state. */
        if(c->configured) configure(p,0,0,0);
        return 0;
    case 13:
        CHECK(!n);
        return 0;
    }
    return -1;
}

static int dispatch(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    unsigned slot=0,k=lookup(p,id,&slot);
    switch(k) {
    case DISPLAY:
        CHECK(n==1);
        if(!op) {
            CHECK(!create(p,SYNC,a[0]));
            return done(p,&p->id[SYNC],next_serial());
        }
        CHECK(op==1 && !create(p,REGISTRY,a[0]));
        for(unsigned i=1;i<global_limit();i++) {
            word desc[16]={0};
            unsigned len=describe(desc,i);
            CHECK(!queue(p,a[0],0,desc,len));
        }
        return 0;
    case REGISTRY:
        CHECK(!op && n && description_valid(a,n-1));
        return bind_global(p,a[0],a[n-1]);
    case COMPOSITOR:
        CHECK(n==1);
        if(!op) return create(p,p->id[SURFACE] ? POP_SURFACE:SURFACE,a[0]);
        CHECK(op==1 && available(p,a[0]));
        for(unsigned i=0;i<REGIONS;i++) if(!c->regions[i].id) {
            c->regions[i]=(region_t){.id=a[0]};
            return 0;
        }
        return -1;
    case REGION: {
        region_t *r=&c->regions[slot];
        if(!op && !n) return remove_id(p,&r->id);
        CHECK((op==1 || op==2) && n==4 && r->count<RECTS);
        CHECK((int)a[2]>0 && (int)a[3]>0);
        unsigned i=r->count++;
        r->ops[i].x=a[0]; r->ops[i].y=a[1];
        r->ops[i].w=a[2]; r->ops[i].h=a[3];
        r->ops[i].add=op==1;
        return 0;
    }
    case POSITIONER: case POP_SURFACE: case POP_XDG: case POP_ROLE:
        return popup_request(p,k,op,a,n);
    case WM:
        if(op==1 && n==1) {
            CHECK(!create(p,POSITIONER,a[0]));
            c->positioner=(positioner_t){0};
            return 0;
        }
        if(op==2 && n==2 && a[1] && a[1]==p->id[POP_SURFACE])
            return create(p,POP_XDG,a[0]);
        if(!op && !n && !p->id[XDG]) return remove_id(p,&p->id[WM]);
        if(op==3 && n==1) {
            CHECK(c->ping && c->ping==a[0]);
            c->ping=0;
            return 0;
        }
        CHECK(op==2 && n==2 && a[1] && a[1]==p->id[SURFACE] && !c->assigned);
        return create(p,XDG,a[0]);
    case XDG:
        if(!op && !n && !p->id[TOP]) return remove_id(p,&p->id[XDG]);
        if(op==1 && n==1) {
            CHECK(!c->assigned && !create(p,TOP,a[0]));
            c->assigned=1;
            return 0;
        }
        if(op==3 && n==4 && (int)a[2]>0 && (int)a[3]>0) return 0;
        CHECK(op==4 && n==1);
        return ack(p,a[0]);
    case TOP: return top_request(p,op,a,n);
    case SHM:
        CHECK(!op && n==2);
        return make_pool(p,a[0],a[1]);
    case POOL: {
        pool_t *pool=&c->pools[slot];
        if(op==1 && !n) {
            CHECK(!remove_id(p,&pool->id));
            drop_pool(pool);
            return 0;
        }
        CHECK(!op && n==6);
        return make_buffer(p,pool,a);
    }
    case BUFFER: {
        buffer_t *b=&c->buffers[slot];
        CHECK(!op && !n && c->pending!=b && c->popup.pending!=b && !remove_id(p,&b->id));
        if(c->snapshot_source==b) c->snapshot_source=NULL;
        b->pool->refs--;
        drop_pool(b->pool);
        if(!b->pool->data) session_trace("unmap",c);
        return 0;
    }
    case EW_TEXT: case DATA_MANAGER: case DATA_DEVICE: case DATA_SOURCE: case DATA_OFFER:
        return selection_request(p,k==DATA_OFFER ? id:k,op,a,n);
    case SURFACE: return surface_request(p,op,a,n);
    case SEAT: case POINTER: case KEYBOARD: return input_request(p,k,op,a,n);
    }
    return -1;
}

static int receive(connection_t *c) {
#ifdef EWWAYD_LEGACY
    int got=recv(c->fd,(char*)c->input+c->used,sizeof(c->input)-c->used,MSG_DONTWAIT);
    if(got<0 && errno==EAGAIN) return 0;
    if(got<=0) return -1;
#else
    control_t control={0};
    struct iovec vec={(char*)c->input+c->used,sizeof(c->input)-c->used};
    struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=control.bytes,
                       .msg_controllen=sizeof(control.bytes)};
    int got=recvmsg(c->fd,&msg,MSG_DONTWAIT);
    if(got<0 && errno==EAGAIN) return 0;
    if(got<=0) return -1;
    struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
    if(h) {
        CHECK(h->cmsg_level==SOL_SOCKET && h->cmsg_type==SCM_RIGHTS && h->cmsg_len==CMSG_LEN(sizeof(int)));
        int fd;
        memcpy(&fd,CMSG_DATA(h),sizeof(fd));
        if(c->received>=0) { close(fd); return -1; }
        c->received=fd;
    }
    CHECK(!(msg.msg_flags&MSG_CTRUNC));
#endif
    activity=1;
    c->used+=got;
    while(c->used>=8) {
        unsigned bytes=c->input[1]>>16;
        CHECK(bytes>=8 && bytes<=sizeof(c->input) && !(bytes%4));
        if(c->used<bytes) break;
        CHECK(!dispatch(&c->peer,c->input[0],c->input[1]&65535,c->input+2,bytes/4-2));
        c->used-=bytes;
        memmove(c->input,(char*)c->input+bytes,c->used);
    }
    return 0;
}

/* Stop at each descriptor boundary. A short positive sendmsg
 * transfers the descriptor exactly once; EAGAIN leaves ownership here. */
static int flush(connection_t *c) {
    if(!c->queued) return 0;
    int sent;
#ifdef EWWAYD_LEGACY
    CHECK(!c->nfd);
    sent=send(c->fd,c->output,c->queued,MSG_DONTWAIT);
#else
    if(c->nfd && !c->outgoing[0].offset) {
        control_t control={0};
        struct iovec vec={c->output,c->nfd>1 ? c->outgoing[1].offset:c->queued};
        struct msghdr msg={.msg_iov=&vec,.msg_iovlen=1,.msg_control=control.bytes,
                           .msg_controllen=sizeof(control.bytes)};
        struct cmsghdr *h=CMSG_FIRSTHDR(&msg);
        h->cmsg_level=SOL_SOCKET;
        h->cmsg_type=SCM_RIGHTS;
        h->cmsg_len=CMSG_LEN(sizeof(int));
        memcpy(CMSG_DATA(h),&c->outgoing[0].fd,sizeof(int));
        sent=sendmsg(c->fd,&msg,MSG_DONTWAIT);
        if(sent>0) {
            close(c->outgoing[0].fd);
            c->nfd--;
            memmove(c->outgoing,c->outgoing+1,c->nfd*sizeof(*c->outgoing));
        }
    } else {
        sent=send(c->fd,c->output,c->nfd ? c->outgoing[0].offset:c->queued,MSG_DONTWAIT);
    }
#endif
    if(sent<0 && errno==EAGAIN) {
        if(!c->stalled) c->stalled=kernel_tic_ms(0)+10000;
        return 0;
    }
    c->stalled=0;
    if(sent<=0) return -1;
    for(unsigned i=0;i<c->nfd;i++) c->outgoing[i].offset-=sent;
    c->queued-=sent;
    memmove(c->output,(char*)c->output+sent,c->queued);
    return 0;
}

static void disconnect_peer(connection_t *c) {
    if(c->fd<0) return;
    session_trace("drop",c);
    popup_clear(&c->peer);
    selection_drop(&c->peer);
    scene_unmap(&c->peer);
    if(c->received>=0) close(c->received);
    for(unsigned j=0;j<c->nfd;j++) close(c->outgoing[j].fd);
    close(c->fd);
    for(unsigned i=0;i<POOLS;i++) {
        pool_t *pool=&c->pools[i];
        if(pool->data) detach_pool(pool);
    }
    c->fd=-1;
    session_trace("released",c);
    memset(c,0,sizeof(*c));
    c->fd=-1;
}

static void accept_one(void) {
    for(unsigned i=0;i<CLIENTS;i++) if(clients[i].fd<0) {
        connection_t *c=&clients[i];
        c->fd=accept(listener,NULL,NULL);
        if(c->fd<0) return;
        activity=1;
        c->received=-1;
        c->handshake=kernel_tic_ms(0)+15000;
        session_trace("accept",c);
        c->peer.id[DISPLAY]=1;
        c->peer.conn=c;
        return;
    }
    int fd=accept(listener,NULL,NULL);
    if(fd>=0) {
        close(fd);
        klog("EWWAYD_CONNECTION_LIMIT\n");
    }
}

static void iterate(xwin_t *w) {
    accept_one();
    uint64_t tick=kernel_tic_ms(0);
    if(shell_enabled()) shell_tick(tick);
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->fd>=0 && (c->peer.failed || session_expired(c,tick) || receive(c))) disconnect_peer(c);
    }
    input_refresh();
    uint64_t now=kernel_tic_ms(0);
    if(now>=next_frame) {
        int presented=1;
        if(redraw) {
            if(w) xwin_repaint(w);
#ifndef EWWAYD_LEGACY
            else presented=native_present()==0;
#endif
            if(presented) redraw=0;
        }
        for(unsigned i=0;i<CLIENTS;i++) {
            connection_t *c=&clients[i];
            if(!c->pixels || !presented) continue;
            enter_output(&c->peer);
            if(c->popup.frame && c->popup.pixels) {
                done(&c->peer,&c->peer.id[POP_FRAME],(word)now);
                c->popup.frame=0;
            }
            if(!c->frames[0].id) continue;
            if(scene_occluded(&c->peer)) {
                if(now<c->callback_deadline) continue;
                c->callback_deadline=now+100;
            } else c->callback_deadline=0;
            /* Compact uncommitted frame requests to preserve FIFO order
             * when one batch spans the end of a compositor frame. */
            unsigned pending=0;
            for(unsigned j=0;j<CALLBACKS;j++) {
                callback_t *cb=&c->frames[j];
                if(cb->committed) done(&c->peer,&cb->id,(word)now);
                else if(cb->id) c->frames[pending++]=*cb;
            }
            memset(c->frames+pending,0,(CALLBACKS-pending)*sizeof(callback_t));
        }
        next_frame=now+16;
    }
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->fd>=0 && (c->peer.failed || flush(c))) disconnect_peer(c);
    }

}

static void resized(xwin_t *w) {
    if(w->xinfo->wsr.w<=0 || w->xinfo->wsr.h<=0) return;
    desktop_w=w->xinfo->wsr.w;
    desktop_h=w->xinfo->wsr.h;
    for(unsigned i=0;i<CLIENTS;i++) {
        peer_t *p=&clients[i].peer;
        if(clients[i].pixels) scene_constrain(p);
        if(p->id[OUTPUT]) output_mode(p,OUTPUT);
    }
    redraw=1;
}

static int nested_session(void) {
    x_t x;
    x_init(&x,NULL);
    xwin_t *w=xwin_open(&x,-1,80,80,desktop_w,desktop_h,"Wayland",XWIN_STYLE_NORMAL);
    CHECK(w && w->xinfo && w->fd>0);
    scene_init();
    input_init(w);
    if(gk_mode) shell_init();
    w->on_repaint=scene_paint;
    w->on_resize=resized;
    CHECK(xwin_set_visible(w,true)>=0);
    resized(w);
    x_set_app_name(&x,getenv("X_APP_NAME"));
    klog("EWWAYD_READY\n");
    /* x_run invokes on_loop only when its event queue is empty. Cap each
     * host batch to keep client traffic moving during continuous drags. */
    while(!x.terminated) {
        xwin_retry_pending_presents();
        xevent_t event;
        unsigned n=0;
        while(n<16 && !x.terminated && !x_poll_event(&x,&event)) {
            xwin_dispatch_event(&x,&event);
            n++;
        }
        if(x.terminated) break;
        iterate(w);
        if(n<16) x_wait_event_timeout(&x,xwin_present_pending() ? 2000:8000);
    }
    dev_cntl("/dev/x",X_DCNTL_QUIT,NULL,NULL);
    xwin_close(w);
    xwin_destroy(w);
    return 0;
}

#ifndef EWWAYD_LEGACY
/* AF_UNIX readiness is routed through ipc_wait_sources. Input drivers
 * without reliable poll events still need a bounded periodic check. */
static void wait_native(unsigned idle) {
    struct pollfd watch[CLIENTS+1]={{.fd=listener,.events=POLLIN}};
    unsigned n=1;
    int pending=redraw;
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->fd<0) continue;
        watch[n++]=(struct pollfd){.fd=c->fd,.events=POLLIN|(c->queued ? POLLOUT:0)};
        if(c->frames[0].id || c->popup.frame) pending=1;
    }
    int timeout=idle>=32 ? 12:4;
    uint64_t now=kernel_tic_ms(0);
    if(pending && next_frame<=now) return;
    if(pending && next_frame-now<(unsigned)timeout) timeout=(int)(next_frame-now);
    if(poll(watch,n,timeout)<0 && errno!=EINTR) usleep(timeout*1000);
}

static int direct_session(void) {
    CHECK(!native_init());
    scene_init();
    input_init(NULL);
    shell_init();
    redraw=1;
    klog("EWWAYD_READY\n");
    unsigned idle=0;
    for(;;) {
        activity=0;
        native_poll();
        if(redraw) activity=1;
        iterate(NULL);
        if(activity) idle=0;
        else if(idle<32) idle++;
#ifdef EW_P5_TRACE
        frame_loops++;
        if(!activity) frame_idle++;
#endif
        wait_native(idle);
    }
}

#endif

int main(int argc,char **argv) {
#ifndef EWWAYD_LEGACY
    if(argc==3 && !strcmp(argv[1],"launch"))
        return native_session() || shell_cli(argv[2]);
#endif
    if(argc==3 && !strcmp(argv[1],"app")) return shell_app(argv[2]);
#ifdef EWWAYD_LEGACY
    /* Keep the old-board build nested. It must not compete for /dev/disp0. */
    gk_mode=argc==2 && !strcmp(argv[1],"gk");
    if(gk_mode) { desktop_w=1280; desktop_h=800; }
    else if(argc>1 && strcmp(argv[1],"client")) return 1;
    klog("EWWAYD_LEGACY AF_UNIX+SysV no-SCM_RIGHTS\n");
#else
#ifdef EWWAYD_GK_NATIVE
    if(argc==2 && !strcmp(argv[1],"capture")) return native_stats();
    shell_p4_path=argc && !strcmp(argv[0],"/home/misa/wlp4/ewwayd");
    if(argc && !strcmp(argv[0],"/home/misa/wlp5/ewwayd")) shell_p4_path=5;
    native_mode=gk_mode=argc==2 && !strcmp(argv[1],"gk-native");
    if(!native_mode && (argc<2 || (strcmp(argv[1],"negative") && strcmp(argv[1],"client"))))
        return 1;
#else
    native_mode=argc==2 && !strcmp(argv[1],"native");
#endif
    if(argc==2 && !strcmp(argv[1],"negative")) return negative_client();
#endif
    if(argc>=2 && !strcmp(argv[1],"client")) return demo_client(argc,argv);
#ifndef EWWAYD_LEGACY
    if(native_mode) CHECK(!native_session());
#endif
    listener=socket(AF_UNIX,SOCK_STREAM,0);
    /* PX_CONNECT enforces write permission on the bound socket. */
    mode_t saved=native_mode ? umask(0077):0;
    int bound=listener>=0 && !bind(listener,(const struct sockaddr*)&endpoint,sizeof(endpoint));
    if(native_mode) umask(saved);
    CHECK(bound);
    CHECK(!listen(listener,CLIENTS) && !fcntl(listener,F_SETFL,O_NONBLOCK));
    for(unsigned i=0;i<CLIENTS;i++) clients[i].fd=-1;
#ifdef EWWAYD_LEGACY
    int rc=nested_session();
#else
    int rc=native_mode ? direct_session():nested_session();
#endif
    for(unsigned i=0;i<CLIENTS;i++) disconnect_peer(&clients[i]);
    close(listener);
    scene_finish();
#ifndef EWWAYD_LEGACY
    if(native_mode) native_finish();
#endif
    return rc;
}

void server_child_close(void) {
    close(listener);
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->fd<0) continue;
        close(c->fd);
        if(c->received>=0) close(c->received);
        for(unsigned j=0;j<c->nfd;j++) close(c->outgoing[j].fd);
    }
}
