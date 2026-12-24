#include "state.h"
#include "snapshot-cache.h"

snapshot_cache_t resize_spare;
#include "shell.h"
#include <ewoksys/kernel_tic.h>

/* The socket ABI has no SO_PEERCRED. Charge all connections together to
 * this single-user desktop, never to a uid supplied by a client. */
enum { MAP_BYTES=64u<<20, IMAGE_BYTES=64u<<20, TOTAL_BYTES=96u<<20 };
typedef struct { unsigned maps,images,connections,fds; } usage_t;

static usage_t usage(void) {
    usage_t u={0};
    for(unsigned i=0;i<LINKS;i++) {
        connection_t *c=&links[i];
        if(c->fd<0) continue;
        u.connections++;
        u.fds+=1+c->nfd+(c->received>=0);
        for(unsigned j=0;j<POOLS;j++) u.maps+=c->pools[j].size;
    }
    for(unsigned i=0;i<CLIENTS;i++) {
        connection_t *c=&clients[i];
        if(c->pixels || c->sprite) u.images+=4*c->peer.w*c->peer.h;
        if(c->popup.pixels) u.images+=4*c->popup.w*c->popup.h;
        if(c->map.raw) u.images+=4*c->map.w*c->map.h;
        if(c->popup.map.raw) u.images+=4*c->popup.map.w*c->popup.map.h;
    }
    return u;
}

void session_trace(const char *event,connection_t *c) {
#ifdef EW_P5_TRACE
    usage_t u=usage();
    if(c && c->owner && !c->app_uuid) c=c->owner;
    klog("P5_RESOURCE t_ms=%llu event=%s uuid=%u connections=%u fds=%u maps=%u snapshots=%u\n",
         (unsigned long long)kernel_tic_ms(0),event,c ? c->app_uuid:0,
         u.connections,u.fds,u.maps,u.images);
#else
    (void)event;
    (void)c;
#endif
}

static int allowed(connection_t *c,usage_t u) {
    /* The spare must never displace a live mapping or exceed the
     * aggregate budget, even during an allocate-before-free resize. */
    if(u.images+resize_spare.bytes>IMAGE_BYTES ||
       u.maps+u.images+resize_spare.bytes>TOTAL_BYTES) snapshot_trim(&resize_spare);
    if(u.maps<=MAP_BYTES && u.images<=IMAGE_BYTES && u.maps+u.images<=TOTAL_BYTES) return 1;
    session_trace("limit",c);
    shell_limit();
    return 0;
}

int session_pool(unsigned bytes) {
    usage_t u=usage();
    u.maps+=bytes;
    return allowed(NULL,u);
}

int session_budget(connection_t *c,unsigned bytes,int popup) {
    usage_t u=usage();
    /* Keep charging the old snapshot until its replacement is allocated. */
    (void)popup;
    u.images+=bytes;
    return allowed(c,u);
}

int session_expired(connection_t *c,uint64_t now) {
    if((c->handshake && now>=c->handshake) || (c->stalled && now>=c->stalled)) {
        session_trace("timeout",c);
        return 1;
    }
    return 0;
}
