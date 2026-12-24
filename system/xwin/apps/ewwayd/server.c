#include "wm.h"
#include "lock.h"
#include "services.h"
#include "state.h"
#include "snapshot-cache.h"
#include "native.h"
#ifndef EWWAYD_LEGACY
#include "session-query.h"
#endif
#include "shell.h"
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vdevice.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/stat.h>
#include <stdlib.h>

connection_t clients[CLIENTS],links[LINKS];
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
static unsigned local_kind(peer_t *p,word id,unsigned *slot) {
    if(!id) return 0;
    connection_t *c=p->conn;
    for(unsigned i=0;i<8;i++) {
        if(c->offers[i]==id) return DATA_OFFER;
        if(c->sources[i]==id) return DATA_SOURCE;
    }
    for(unsigned i=1;i<KINDS;i++) if(p->id[i]==id) return i;
    for(unsigned i=0;i<POOLS;i++) if(c->pools[i].id==id) { *slot=i; return POOL; }
    for(unsigned i=0;i<BUFFERS;i++) if(c->buffers[i].id==id) { *slot=i; return BUFFER; }
    for(unsigned i=0;i<REGIONS;i++) if(c->regions[i].id==id) { *slot=i; return REGION; }
    for(unsigned i=0;i<CALLBACKS;i++) if(c->frames[i].id==id) { *slot=i; return FRAME; }
    return 0;
}

/* Client-created ids are unique over the entire transport. Global,
 * seat and data-device ids are mirrored into window peers for event delivery;
 * requests for these always resolve to the link before checking windows. */
static unsigned resolve(connection_t *link,word id,unsigned *slot,peer_t **target) {
    *target=&link->peer;
    unsigned kind=local_kind(*target,id,slot);
    if(kind) return kind;
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *w=&clients[i];
        if(w->owner!=link) continue;
        *target=&w->peer;
        kind=local_kind(*target,id,slot);
        if(kind) return kind;
    }
    return 0;
}

static unsigned lookup(peer_t *p,word id,unsigned *slot) {
    peer_t *target;
    return resolve(p->conn->owner,id,slot,&target);
}

static void mirror(connection_t *w) {
    peer_t *dst=&w->peer,*src=&w->owner->peer;
    for(unsigned k=1;k<=GESTURE;k++) dst->id[k]=src->id[k];
    dst->id[POINTER]=src->id[POINTER];
    dst->id[TOUCH]=src->id[TOUCH];
    dst->id[KEYBOARD]=src->id[KEYBOARD];
    dst->id[DATA_DEVICE]=src->id[DATA_DEVICE];
}

static void mirror_all(connection_t *link) {
    for(unsigned i=0;i<CLIENTS;i++)
        if(clients[i].owner==link) mirror(&clients[i]);
}

int object_available(peer_t *p,word id) {
    unsigned unused;
    return id && id<0xff000000 && !lookup(p,id,&unused);
}

int create(peer_t *p,unsigned kind,word id) {
    CHECK(object_available(p,id) && !p->id[kind]);
    p->id[kind]=id;
    if(p->conn==p->conn->owner) mirror_all(p->conn);
    return 0;
}

int queue(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn->owner;
    unsigned bytes=(n+2)*4;
    if(!id || p->failed || n>1024 || c->queued+bytes>sizeof(c->output)) {
        c->peer.failed=p->failed=1;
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
    connection_t *c=p->conn->owner;
    unsigned pos=c->queued;
    if(fd<0 || c->nfd>=OUTPUT_FDS || queue(p,id,op,a,n)) {
        if(fd>=0) close(fd);
        c->peer.failed=p->failed=1;
        return -1;
    }
    c->outgoing[c->nfd].fd=fd;
    c->outgoing[c->nfd++].offset=pos;
    return 0;
}

int remove_id(peer_t *p,word *id) {
    EVENT(1,1,*id);
    *id=0;
    if(p->conn==p->conn->owner) mirror_all(p->conn);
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
    CHECK(object_available(p,id) && size && size<=MAX_POOL);
    pool_t *pool=NULL;
    unsigned total=size;
    for(unsigned i=0;i<POOLS;i++) {
        if(!c->pools[i].data) pool=&c->pools[i];
        total+=c->pools[i].size;
    }
    CHECK(pool && total<=3u*MAX_POOL && session_pool(size));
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
    CHECK(object_available(p,a[0]) && a[2] && a[2]<=MAX_SIDE && a[3] && a[3]<=MAX_SIDE);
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
    if(p->conn->owner->version[kind]>=2) {
        EVENT(p->id[kind],3,1);
        CHECK(!queue(p,p->id[kind],2,NULL,0));
    }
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
    int visible=scene_visible(p);
    CHECK(!update_outputs(p,p->id[SURFACE],&c->entered,p->x,p->y,visible ? p->w:0,visible ? p->h:0));
    popup_t *m=&c->popup;
    if(m->pixels) return update_outputs(p,p->id[POP_SURFACE],&m->entered,p->x+m->x,p->y+m->y,visible ? m->w:0,visible ? m->h:0);
    return 0;
}

static int bind_global(peer_t *p,unsigned kind,word id) {
    CHECK((kind<global_limit() || (kind>=EW_WINDOW && kind<=GESTURE && native_mode)) && !create(p,kind,id));
    if(kind>=EW_WINDOW) return 0;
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
        for(unsigned i=0;i<CLIENTS;i++)
            if(clients[i].owner==p->conn && clients[i].pixels) CHECK(!enter_output(&clients[i].peer));
        return 0;
    } else if(kind==SEAT) return input_bind(p);
    return 0;
}

void configure(peer_t *p,int w,int h,int resizing) {
    connection_t *c=p->conn;
    if(c->outstanding>=CONFIGS) { p->failed=1; return; }
    word args[6]={w,h,0};
    unsigned n=3;
    if(c->mode==WM_MAX) args[n++]=1;
    if(c->mode==WM_FULL) args[n++]=2;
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

static void orphan(peer_t *p) {
    for(unsigned i=0;i<CLIENTS;i++) if(clients[i].parent==p) {
        clients[i].parent=NULL;
        clients[i].modal=0;
        scene_parent(&clients[i].peer);
    }
}

static int unmap_surface(peer_t *p) {
    connection_t *c=p->conn;
    CHECK(!update_outputs(p,p->id[SURFACE],&c->entered,0,0,0,0));
    popup_clear(p);
    scene_unmap(p);
    free(c->map.raw);
    c->map.raw=NULL;
    orphan(p);
    c->parent=NULL;
    c->modal=c->minimized=c->initial_state=c->sent_minimized=c->mode=c->head=c->previous=0;
    c->normal=(grect_t){0};
    c->text_token=0;
    c->app_id[0]=0;
    c->entered=c->configured=c->acknowledged=c->outstanding=0;
    c->min_w=c->min_h=c->max_w=c->max_h=0;
    c->next_min_w=c->next_min_h=c->next_max_w=c->next_max_h=0;
    c->title[0]=0;
    c->app=c->app_pid=c->app_uuid=c->start_id=0;
    /* A deliberately unmapped surface may remain idle alongside mapped
     * siblings. It must not impose a new handshake on those windows. */
    c->handshake=0;
    /* Last-window teardown can leave the socket alive for a new surface.
     * Keep the link's idle limit even if the surface slot is destroyed. */
    for(unsigned i=0;i<CLIENTS;i++)
        if(clients[i].owner==c->owner && clients[i].pixels) return 0;
    c->owner->handshake=kernel_tic_ms(0)+15000;
    return 0;
}

/* The scene and shell always see logical, premultiplied pixels. Preserve
 * an unscaled private copy only for transformed surfaces: a later state-only
 * commit may change the transform after buffer.release and buffer.destroy. */
int mapped_snapshot(connection_t *c,mapping_t *m,buffer_t *b,word **pixels,
                    unsigned *width,unsigned *height,int popup) {
    unsigned w=b ? b->w:m->raw ? m->w:*width;
    unsigned h=b ? b->h:m->raw ? m->h:*height;
    unsigned scale=m->scale ? m->scale:1;
    CHECK(w && h && !(w%scale) && !(h%scale));
    unsigned lw=(m->transform&1 ? h:w)/scale,lh=(m->transform&1 ? w:h)/scale;
    CHECK(!popup || (*width==lw && *height==lh));
    int transformed=scale!=1 || m->transform;
    if(b && !transformed) {
        free(m->raw);
        m->raw=NULL;
        m->dirty=0;
        return 0;
    }
    int resize=!*pixels || *width!=lw || *height!=lh;
    int raw=!m->raw || m->w!=w || m->h!=h;
    unsigned bytes=(raw ? w*h*4:0)+(resize ? lw*lh*4:0);
    CHECK(!bytes || session_budget(c,bytes,popup));
    if(raw) {
        word *new_raw=malloc(w*h*4);
        CHECK(new_raw);
        if(!b) memcpy(new_raw,*pixels,w*h*4);
        free(m->raw);
        m->raw=new_raw;
        m->w=w;
        m->h=h;
    }
    if(b) {
        for(unsigned y=0;y<h;y++)
            memcpy(m->raw+y*w,b->pool->data+b->offset+y*b->stride,w*4);
        if(b->format) for(unsigned i=0;i<w*h;i++) m->raw[i]|=0xff000000;
    }
    if(resize) {
        word *out=malloc(lw*lh*4);
        CHECK(out);
        free(*pixels);
        *pixels=out;
    }
    *width=lw;
    *height=lh;
    for(unsigned y=0;y<lh;y++) for(unsigned x=0;x<lw;x++) {
        unsigned u=x*scale,v=y*scale;
        if(m->transform&4) u=(lw-1-x)*scale;
        unsigned index;
        switch(m->transform&3) {
        case 1: index=(h-1-u)*w+v; break;
        case 2: index=(h-1-v)*w+w-1-u; break;
        case 3: index=u*w+w-1-v; break;
        default: index=v*w+u; break;
        }
        (*pixels)[y*lw+x]=m->raw[index];
    }
    if(!transformed) { free(m->raw); m->raw=NULL; }
    m->dirty=0;
#ifdef EW_P5_TRACE
    frame_copies+=4*((b ? w*h:0)+lw*lh);
    frame_allocs+=resize+raw;
#endif
    return 1;
}

static int commit(peer_t *p) {
    connection_t *c=p->conn;
    CHECK(p->id[TOP]);
    /* Clients can replace both constraints in either order within a commit.
     * Zero is the protocol's unconstrained value on each individual axis. */
    CHECK(!c->next_max_w || c->next_min_w<=c->next_max_w);
    CHECK(!c->next_max_h || c->next_min_h<=c->next_max_h);
    int constraints=c->min_w!=c->next_min_w || c->min_h!=c->next_min_h ||
                    c->max_w!=c->next_max_w || c->max_h!=c->next_max_h;
    c->min_w=c->next_min_w; c->min_h=c->next_min_h;
    c->max_w=c->next_max_w; c->max_h=c->next_max_h;
    if(constraints && c->pixels && c->workspace==wm_space && wm_modes[wm_space]) wm_reflow(focus);
    if(c->input_changed) {
        c->input_region=c->pending_input;
        c->input_changed=0;
    }
    for(unsigned i=0;i<CALLBACKS;i++)
        if(c->frames[i].id) c->frames[i].committed=1;
    buffer_t *b=c->pending;
    if(!c->configured) {
        CHECK(!b);
        if(c->initial_state) {
            int op=c->initial_state;
            c->initial_state=0;
            scene_state(p,op);
        }
        if(!c->configured) configure(p,0,0,0);
    }
    if(!c->attached) {
        c->damage=(damage_t){0};
        if(!c->pixels || !c->map.dirty) return 0;
        scene_damage_window(p);
        CHECK(mapped_snapshot(c,&c->map,NULL,&c->pixels,&p->w,&p->h,0)>0);
        c->snapshot_source=NULL;
        scene_constrain(p);
        scene_damage_window(p);
        return enter_output(p);
    }
    c->attached=0;
    c->pending=NULL;
    if(!b) { c->damage=(damage_t){0}; return c->pixels ? unmap_surface(p):0; }
    CHECK(c->acknowledged);
    int first=!c->pixels;
    int resize;
    unsigned old_w=p->w,old_h=p->h;
    if(!first && (c->map.scale>1 || c->map.transform)) scene_damage_window(p);
    int mapped=mapped_snapshot(c,&c->map,b,&c->pixels,&p->w,&p->h,0);
    CHECK(mapped>=0);
    if(mapped) {
        resize=first || p->w!=old_w || p->h!=old_h;
        if(!resize) scene_damage_window(p);
    } else {
        resize=first || p->w!=b->w || p->h!=b->h;
        if(resize) {
            unsigned bytes=b->w*b->h*4;
            CHECK(session_budget(c,bytes,0));
            word *copy=native_mode ? snapshot_take(&resize_spare,bytes):NULL;
#ifdef EW_P5_TRACE
            if(!copy) frame_allocs++;
            else klog("P20_REUSE bytes=%u\n",bytes);
#endif
            if(!copy) {
                copy=malloc(bytes);
                if(!copy && resize_spare.pixels) {
                    snapshot_trim(&resize_spare);
                    copy=malloc(bytes);
                }
            }
            CHECK(copy);
            if(!first) scene_damage_window(p);
            if(native_mode) snapshot_keep(&resize_spare,c->pixels,old_w*old_h*4,kernel_tic_ms(0));
            else free(c->pixels);
            c->pixels=copy;
            p->w=b->w; p->h=b->h;
#ifdef EW_P5_TRACE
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
    }
    c->damage=(damage_t){0};
    c->snapshot_source=mapped ? NULL:b;
    c->opaque=b->format==1;
    CHECK(!queue(p,b->id,0,NULL,0));
    c->handshake=c->owner->handshake=0;
    if(first) {
        if(c->parent && !c->parent->conn->pixels) {
            c->parent=NULL;
            c->modal=0;
        }
        scene_map(p);
    } else if(resize) {
        scene_constrain(p);
        scene_damage_window(p);
        if(c->mode==WM_TILED)
            klog("P14_COMMIT app=%u x=%d y=%d w=%u h=%u\n",c->app,p->x,p->y,p->w,p->h);
    }
    CHECK(!enter_output(p));
    return 0;
}

peer_t *auxiliary(peer_t *link,word surface,unsigned role) {
    unsigned slot;
    peer_t *p;
    if(resolve(link->conn,surface,&slot,&p)!=SURFACE || p->id[XDG]) return NULL;
    connection_t *c=p->conn;
    if(c->assigned && c->assigned!=(int)role) return NULL;
    c->assigned=role;
    c->handshake=0;
    return p;
}

static int commit_aux(peer_t *p) {
    connection_t *c=p->conn;
    image_damage(p);
    buffer_t *b=c->pending;
    if(c->assigned==ROLE_DRAG) {
        if(c->attached && !b) {
            free(c->sprite);
            free(c->map.raw);
            c->sprite=c->map.raw=NULL;
            p->w=p->h=0;
        } else if(b || (c->sprite && c->map.dirty)) {
            int transformed=mapped_snapshot(c,&c->map,b,&c->sprite,&p->w,&p->h,0);
            CHECK(transformed>=0);
            if(!transformed) {
                if(!c->sprite || p->w!=b->w || p->h!=b->h) {
                    unsigned bytes=b->w*b->h*4;
                    CHECK(session_budget(c,bytes,0));
                    word *image=malloc(bytes);
                    CHECK(image);
                    free(c->sprite);
                    c->sprite=image;
                    p->w=b->w; p->h=b->h;
                }
                for(unsigned y=0;y<b->h;y++)
                    memcpy(c->sprite+y*b->w,b->pool->data+b->offset+y*b->stride,b->w*4);
                if(b->format) for(unsigned i=0;i<b->w*b->h;i++) c->sprite[i]|=0xff000000;
            }
        }
        if(b) {
            int64_t x=(int64_t)c->off_x+c->pending_dx,y=(int64_t)c->off_y+c->pending_dy;
            CHECK(x>=-MAX_SIDE && x<=MAX_SIDE && y>=-MAX_SIDE && y<=MAX_SIDE);
            c->off_x=x;
            c->off_y=y;
        }
    }
    image_damage(p);
    if(b) CHECK(!queue(p,b->id,0,NULL,0));
    c->attached=0;
    c->pending=NULL;
    c->damage=(damage_t){0};
    for(unsigned i=0;i<CALLBACKS;i++) if(c->frames[i].id) c->frames[i].committed=1;
    return 0;
}

static int surface_request(peer_t *p,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    unsigned slot=0;
    switch(op) {
    case 0:
        CHECK(!n && !p->id[XDG]);
        drag_unmap(p,p->id[SURFACE]);
        free(c->sprite);
        free(c->map.raw);
        c->sprite=c->map.raw=NULL;
        for(unsigned i=0;i<CALLBACKS;i++)
            if(c->frames[i].id) CHECK(!remove_id(p,&c->frames[i].id));
        c->input_region=(region_t){0};
        c->assigned=c->attached=c->input_changed=0;
        c->damage=(damage_t){0};
        c->pending=NULL;
        CHECK(!remove_id(p,&p->id[SURFACE]));
        if(!p->id[POP_SURFACE]) {
            memset(c,0,sizeof(*c));
            c->fd=-1;
        }
        return 0;
    case 1:
        CHECK(n==3 && ((!a[1] && !a[2]) || c->assigned>=ROLE_DRAG));
        c->pending_dx=a[1];
        c->pending_dy=a[2];
        CHECK(!a[0] || lookup(p,a[0],&slot)==BUFFER);
        c->pending=a[0] ? &c->owner->buffers[slot]:NULL;
        c->attached=1;
        return 0;
    case 2:
        CHECK(n==4);
        damage_add(&c->damage,(grect_t){a[0],a[1],a[2],a[3]},MAX_SIDE,MAX_SIDE);
        return 0;
    case 3:
        CHECK(n==1 && object_available(p,a[0]));
        for(unsigned i=0;i<CALLBACKS;i++) if(!c->frames[i].id) {
            c->frames[i]=(callback_t){a[0],0};
            return 0;
        }
        return -1;
    case 4: /* Opaque region is an optional optimization hint. */
    case 5:
        CHECK(n==1 && (!a[0] || lookup(p,a[0],&slot)==REGION));
        if(op==5) {
            c->pending_input=a[0] ? c->owner->regions[slot]:(region_t){0};
            c->input_changed=1;
        }
        return 0;
    case 6:
        CHECK(!n);
        return c->assigned>=ROLE_DRAG ? commit_aux(p):commit(p);
    }
    return -1;
}

static int top_request(peer_t *p,unsigned op,const word *a,unsigned n) {
    connection_t *c=p->conn;
    switch(op) {
    case 0:
        CHECK(!n && !unmap_surface(p));
        return remove_id(p,&p->id[TOP]);
    case 1: {
        CHECK(n==1);
        peer_t *parent=NULL;
        unsigned slot;
        if(a[0]) CHECK(resolve(c->owner,a[0],&slot,&parent)==TOP);
        for(peer_t *q=parent;q;q=q->conn->parent) CHECK(q!=p);
        c->parent=parent;
        if(!parent) c->modal=0;
        scene_parent(p);
        return 0;
    }
    case 2:
    case 3: {
        CHECK(n>1 && a[0] && a[0]<=4*(n-1) && padded_words(a[0])==n-1);
        const char *s=(const char*)(a+1);
        CHECK(!s[a[0]-1] && strlen(s)==a[0]-1);
        if(op==3) {
            size_t len=strcspn(s,"@");
            if(len>=sizeof(c->app_id)) len=sizeof(c->app_id)-1;
            memcpy(c->app_id,s,len);
            c->app_id[len]=0;
            if(shell_enabled()) {
                CHECK(!shell_identify(p,s));
                if(c->app) {
                    connection_t *link=c->owner;
                    CHECK(!link->app || (link->app==c->app && link->app_pid==c->app_pid &&
                                        link->app_uuid==c->app_uuid));
                    link->app=c->app;
                    link->app_pid=c->app_pid;
                    link->app_uuid=c->app_uuid;
                }
            }
        }
        if(op==2) {
            /* Native captions are decoded by the bounded shell renderer. */
            unsigned i=0;
            for(;i<sizeof(c->title)-1 && s[i];i++) {
                unsigned char ch=s[i];
                c->title[i]=(ch>=32 && (ch<=126 || shell_enabled())) ? ch:'?';
            }
            if(s[i]) while(i && (s[i]&0xc0)==0x80) --i;
            c->title[i]=0;
            redraw=1;
        }
        return 0;
    }
    case 4: /* show_window_menu is an optional compositor policy */
        CHECK(n==4 && a[0] && a[0]==p->id[SEAT]);
        return 0;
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
    case 9: case 10: case 11: case 12: case 13:
        CHECK(n==(op==11 ? 1u:0u));
        if(op==11) {
            c->head=0;
            if(a[0]) {
                unsigned slot=0,k=lookup(p,a[0],&slot);
                CHECK(k==OUTPUT || (k>=EXTRA_OUTPUT && k<EW_WINDOW));
                c->head=k==OUTPUT ? 1:k-EXTRA_OUTPUT+2;
            }
        }
        if(!c->configured) c->initial_state=op;
        else scene_state(p,op);
        return 0;
    }
    return -1;
}

static int new_surface(connection_t *link,word id) {
    unsigned count=0;
    connection_t *slot=NULL;
    for(unsigned i=0;i<CLIENTS;i++) {
        if(clients[i].owner==link) count++;
        if(!slot && clients[i].fd<0) slot=&clients[i];
    }
    CHECK(slot && count<WINDOWS && object_available(&link->peer,id));
    slot->owner=link;
    slot->fd=link->fd;
    slot->app_pid=link->app_pid;
    slot->app_uuid=link->app_uuid;
    slot->peer.conn=slot;
    slot->peer.id[SURFACE]=id;
    slot->handshake=kernel_tic_ms(0)+15000;
    mirror(slot);
    return 0;
}

/* Surface role is not known at create_surface. Migrate a still-blank
 * surface to the parent's transient storage only at get_popup. */
static int bind_popup(peer_t *p,const word *a) {
    peer_t *parent;
    unsigned slot;
    connection_t *c=p->conn,*link=c->owner;
    CHECK(resolve(link,a[1],&slot,&parent)==XDG && parent!=p && parent->id[TOP]);
    CHECK(!c->assigned && !c->attached && !c->frames[0].id && !parent->id[POP_SURFACE]);
    parent->conn->popup.map=c->map;
    parent->id[POP_SURFACE]=p->id[SURFACE];
    parent->id[POP_XDG]=p->id[XDG];
    memset(c,0,sizeof(*c));
    c->fd=-1;
    return popup_request(parent,POP_XDG,2,a,3);
}

static int window_request(connection_t *link,unsigned op,const word *a,unsigned n) {
    peer_t *p;
    unsigned slot;
    CHECK(n && resolve(link,a[0],&slot,&p)==TOP);
    if(!op && n==2 && a[1]<=1) {
        CHECK(!a[1] || p->conn->parent);
        p->conn->modal=a[1];
        scene_parent(p);
        return 0;
    }
    CHECK(op==1 && n==1);
    if(p->conn->pixels) set_focus(p);
    return 0;
}

static int dispatch(peer_t *p,word id,unsigned op,const word *a,unsigned n) {
    connection_t *link=p->conn;
    unsigned slot=0,k=resolve(link,id,&slot,&p);
    CHECK(k);
    connection_t *c=p->conn;
    if((k==SURFACE || k==POP_SURFACE) && op>=7) {
        mapping_t *map=k==SURFACE ? &c->map:&c->popup.map;
        unsigned v=link->version[COMPOSITOR];
        if(op==9 && v>=4 && n==4) op=2; /* transformed copies always refresh in full */
        else {
            CHECK(n==1);
            if(op==7 && v>=2 && a[0]<8) map->transform=a[0];
            else if(op==8 && v>=3 && (int)a[0]>0) map->scale=a[0];
            else return -1;
            map->dirty=1;
            return 0;
        }
    }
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
            if(native_mode) desc[len-1]=max_version(i);
            CHECK(!queue(p,a[0],0,desc,len));
        }
        if(native_mode) for(unsigned name=EW_WINDOW;name<=GESTURE;name++) {
            word desc[16]={0};
            unsigned len=describe(desc,name);
            CHECK(!queue(p,a[0],0,desc,len));
        }
        return 0;
    case EW_WINDOW:
        return window_request(link,op,a,n);
    case REGISTRY:
        CHECK(!op && n && description_valid(a,n-1));
        CHECK(native_mode || a[n-2]==1);
        c->version[a[0]]=a[n-2];
        return bind_global(p,a[0],a[n-1]);
    case COMPOSITOR:
        CHECK(n==1);
        if(!op) return new_surface(c,a[0]);
        CHECK(op==1 && object_available(p,a[0]));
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
        if(!op && !n) {
            for(unsigned i=0;i<CLIENTS;i++)
                if(clients[i].owner==link) CHECK(!clients[i].peer.id[XDG] && !clients[i].peer.id[POP_XDG]);
            return remove_id(p,&p->id[WM]);
        }
        if(op==3 && n==1) {
            CHECK(c->ping && c->ping==a[0]);
            c->ping=0;
            return 0;
        }
        CHECK(op==2 && n==2 && resolve(link,a[1],&slot,&p)==SURFACE && !p->conn->assigned);
        return create(p,XDG,a[0]);
    case XDG:
        if(op==2 && n==3) return bind_popup(p,a);
        if(!op && !n && !p->id[TOP]) return remove_id(p,&p->id[XDG]);
        if(op==1 && n==1) {
            CHECK(!c->assigned && !create(p,TOP,a[0]));
            c->assigned=ROLE_XDG;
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
        CHECK(!op && !n && !remove_id(p,&b->id));
        for(unsigned i=0;i<CLIENTS;i++) {
            connection_t *w=&clients[i];
            if(w->owner!=link) continue;
            CHECK(w->pending!=b && w->popup.pending!=b);
            if(w->snapshot_source==b) w->snapshot_source=NULL;
        }
        b->pool->refs--;
        drop_pool(b->pool);
        if(!b->pool->data) session_trace("unmap",c);
        return 0;
    }
    case EW_INPUT: case EW_TEXT: case DATA_MANAGER: case DATA_DEVICE: case DATA_SOURCE: case DATA_OFFER:
        return selection_request(p,k,id,op,a,n);
    case SURFACE: return surface_request(p,op,a,n);
    case SEAT: case POINTER: case KEYBOARD: case TOUCH:
        CHECK(!input_request(p,k,op,a,n));
        if(k==SEAT && op==1 && focus && focus->conn->owner==link)
            input_focus(NULL,focus);
        return 0;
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
    selection_drop(&c->peer);
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *w=&clients[i];
        if(w->owner!=c) continue;
        popup_clear(&w->peer);
        scene_unmap(&w->peer);
        free(w->map.raw);
        free(w->sprite);
        orphan(&w->peer);
        memset(w,0,sizeof(*w));
        w->fd=-1;
    }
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
    for(unsigned i=0;i<LINKS;i++) if(links[i].fd<0) {
        connection_t *c=&links[i];
        c->fd=accept(listener,NULL,NULL);
        if(c->fd<0) return;
        activity=1;
        c->owner=c;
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
    drag_tick(tick);
    if(shell_enabled()) shell_tick(tick);
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *w=&clients[i];
        if(w->owner && (w->peer.failed || session_expired(w,tick))) w->owner->peer.failed=1;
    }
    for(unsigned i=0;i<LINKS;i++) {
        connection_t *c=&links[i];
        if(c->fd>=0 && (c->peer.failed || session_expired(c,tick) || receive(c))) disconnect_peer(c);
    }
    input_refresh();
    uint64_t now=kernel_tic_ms(0);
    int enabled=1;
#ifndef EWWAYD_LEGACY
    if(native_mode && native_sleeping()) enabled=0;
#endif
    if(enabled && now>=next_frame) {
        /* An idle scheduler has no outstanding presentation deadline.
         * Start the next burst immediately rather than ticking at 60 Hz. */
        int presented=1,scheduled=!!redraw;
        if(redraw) {
            if(w) xwin_repaint(w);
#ifndef EWWAYD_LEGACY
            else presented=native_present()==0;
#endif
            if(presented) redraw=0;
        }
        for(unsigned i=0;i<CLIENTS;i++) {
            connection_t *c=&clients[i];
            if(c->assigned>=ROLE_DRAG) {
                if(presented) for(unsigned j=0;j<CALLBACKS;j++) {
                    callback_t *cb=&c->frames[j];
                    if(cb->id && cb->committed) {
                        scheduled=1;
                        done(&c->peer,&cb->id,(word)now);
                        cb->committed=0;
                    }
                }
                continue;
            }
            if(!c->pixels || !presented) continue;
            enter_output(&c->peer);
            if(c->peer.id[EW_WINDOW] && c->sent_minimized!=c->minimized) {
                c->sent_minimized=c->minimized;
                queue(&c->peer,c->peer.id[EW_WINDOW],0,(word[]){c->peer.id[TOP],c->minimized},2);
            }
            if(c->popup.frame && c->popup.pixels) {
                scheduled=1;
                done(&c->peer,&c->peer.id[POP_FRAME],(word)now);
                c->popup.frame=0;
            }
            if(!c->frames[0].id) continue;
            scheduled=1;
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
        /* Keep the previous slot during a continuous native burst. Poll
         * wakeup rounding must not compound on each frame. Limit recovery
         * to four ms and start a fresh cadence after a stall or idle. */
        if(!scheduled) next_frame=0;
        else if(native_mode && next_frame && now-next_frame<=4) next_frame+=16;
        else next_frame=now+16;
    }
#ifndef EWWAYD_LEGACY
    if(native_mode) desktop_publish();
#endif
    for(unsigned i=0;i<LINKS;i++) {
        connection_t *c=&links[i];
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
    }
    for(unsigned i=0;i<LINKS;i++) {
        peer_t *p=&links[i].peer;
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
    struct pollfd watch[LINKS+1]={{.fd=listener,.events=POLLIN}};
    unsigned n=1;
    int pending=redraw;
    for(unsigned i=0;i<LINKS;i++) {
        connection_t *c=&links[i];
        if(c->fd<0) continue;
        watch[n++]=(struct pollfd){.fd=c->fd,.events=POLLIN|(c->queued ? POLLOUT:0)};
    }
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->popup.frame && c->popup.pixels) pending=1;
        if((c->pixels || c->assigned>=ROLE_DRAG) &&
           c->frames[0].id && c->frames[0].committed) pending=1;
    }
    int timeout=idle>=32 ? 24:4;
    uint64_t now=kernel_tic_ms(0);
    if(native_sleeping()) { pending=0; timeout=40; }
    if(pending && next_frame<=now) return;
    if(pending && next_frame-now<(unsigned)timeout) timeout=(int)(next_frame-now);
    if(poll(watch,n,timeout)<0 && errno!=EINTR) usleep(timeout*1000);
}

static int direct_session(void) {
    CHECK(!native_init());
    scene_init();
    input_init(NULL);
    shell_init();
    if(lock_init()) return -1;
    redraw=1;
    klog("EWWAYD_READY\n");
    unsigned idle=0;
    for(;;) {
        activity=0;
        native_poll();
        if(resize_spare.pixels && (native_sleeping() || lock_active() ||
           kernel_tic_ms(0)>=resize_spare.expires)) snapshot_trim(&resize_spare);
        if(services_tick() && !lock_active()) redraw=1;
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
    if(argc==5 && !strcmp(argv[1],"services")) return services_worker(argc,argv);
#ifndef EWWAYD_LEGACY
    if(argc==2 && (!strcmp(argv[1],"sleep") || !strcmp(argv[1],"wake"))) {
        int ok=0;
        unsigned action=!strcmp(argv[1],"sleep") ? DISPLAY_SLEEP:DISPLAY_WAKE,reply=0;
        return native_session() || session_query(action,&ok,&reply) || !ok || reply!=action;
    }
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
#ifndef EWWAYD_GK_SYSTEM
    shell_p4_path=argc && !strcmp(argv[0],"/home/misa/wlp4/ewwayd");
    if(argc && !strcmp(argv[0],"/home/misa/wlp5/ewwayd")) shell_p4_path=5;
    if(argc && !strcmp(argv[0],"/home/misa/wlp6/ewwayd")) shell_p4_path=6;
    if(argc && !strcmp(argv[0],"/home/misa/wlp7/ewwayd")) shell_p4_path=7;
    if(argc && !strcmp(argv[0],"/home/misa/wlp8/ewwayd")) shell_p4_path=8;
    if(argc && !strcmp(argv[0],"/home/misa/wlp9/ewwayd")) shell_p4_path=9;
    if(argc && !strcmp(argv[0],"/home/misa/wlp10/ewwayd")) shell_p4_path=10;
    if(argc && !strcmp(argv[0],GK_NSH_DIR "ewwayd")) shell_p4_path=GK_NSH_TRIAL;
    if(argc && !strcmp(argv[0],GK_DPI_DIR "ewwayd")) shell_p4_path=GK_DPI_TRIAL;
    if(argc && !strcmp(argv[0],GK_P13_DIR "ewwayd")) shell_p4_path=GK_P13_TRIAL;
    if(argc && !strcmp(argv[0],GK_FONT_DIR "ewwayd")) shell_p4_path=GK_FONT_TRIAL;
#endif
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
    if(native_mode) {
        CHECK(!native_session());
        services_init(argv[0]);
    }
#endif
    listener=socket(AF_UNIX,SOCK_STREAM,0);
    /* PX_CONNECT enforces write permission on the bound socket. */
    mode_t saved=native_mode ? umask(0077):0;
    int bound=listener>=0 && !bind(listener,(const struct sockaddr*)&endpoint,sizeof(endpoint));
    if(native_mode) umask(saved);
    if(!bound || listen(listener,LINKS) || fcntl(listener,F_SETFL,O_NONBLOCK)) {
        if(listener>=0) close(listener);
        if(native_mode) services_finish();
        return -1;
    }
    for(unsigned i=0;i<CLIENTS;i++) clients[i].fd=-1;
    for(unsigned i=0;i<LINKS;i++) links[i].fd=-1;
#ifdef EWWAYD_LEGACY
    int rc=nested_session();
#else
    int rc=native_mode ? direct_session():nested_session();
#endif
    for(unsigned i=0;i<LINKS;i++) disconnect_peer(&links[i]);
    close(listener);
    scene_finish();
#ifndef EWWAYD_LEGACY
    if(native_mode) { lock_finish(); services_finish(); native_finish(); }
#endif
    return rc;
}

void server_child_close(void) {
    close(listener);
    for(unsigned i=0;i<LINKS;i++) {
        connection_t *c=&links[i];
        if(c->fd<0) continue;
        close(c->fd);
        if(c->received>=0) close(c->received);
        for(unsigned j=0;j<c->nfd;j++) close(c->outgoing[j].fd);
    }
}
