#pragma once
#include <stdlib.h>
#include <stdint.h>

/* A single, private resize spare. Exact size only: every reuse happens on
 * a full copy before publishing the new pixels. No wl_shm mappings here. */
typedef struct {
    void *pixels;
    unsigned bytes;
    uint64_t expires;
} snapshot_cache_t;
extern snapshot_cache_t resize_spare;

static inline void snapshot_trim(snapshot_cache_t *s) {
    free(s->pixels);
    *s=(snapshot_cache_t){0};
}

static inline void snapshot_keep(snapshot_cache_t *s,void *buf,unsigned size,uint64_t now) {
    if(!buf) return;
    if(!size || size>16u*1024*1024) { free(buf); return; }
    snapshot_trim(s);
    *s=(snapshot_cache_t){buf,size,now+1500};
}

static inline void *snapshot_take(snapshot_cache_t *s,unsigned size) {
    if(!s->pixels || s->bytes!=size) return NULL;
    void *buf=s->pixels;
    *s=(snapshot_cache_t){0};
    return buf;
}
