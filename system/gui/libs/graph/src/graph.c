#include <graph/graph.h>
#include <graph/graph_g2d.h>
#include <g2dclient/g2dclient.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <math.h>
#include <limits.h>
#include <sys/shm.h>
#include <ewoksys/klog.h>

#ifdef __cplusplus 
extern "C" { 
#endif

inline uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b) {
    return a << 24 | r << 16 | g << 8 | b;
}

inline uint8_t color_a(uint32_t c) {
    return (c >> 24) & 0xff;
}

inline uint8_t color_r(uint32_t c) {
    return (c >> 16) & 0xff;
}

inline uint8_t color_g(uint32_t c) {
    return (c >> 8) & 0xff;
}

inline uint8_t color_b(uint32_t c) {
    return c & 0xff;
}

inline uint32_t color_gray(uint32_t oc) {
    uint8_t oa = (oc >> 24) & 0xff;
    uint8_t or = (oc >> 16) & 0xff;
    uint8_t og = (oc >> 8)  & 0xff;
    uint8_t ob = oc & 0xff;
    or = (or + og + ob) / 3;
    return argb(oa, or, or, or);
}

inline uint32_t color_reverse(uint32_t oc) {
    uint8_t oa = (oc >> 24) & 0xff;
    uint8_t or = 0xff - ((oc >> 16) & 0xff);
    uint8_t og = 0xff - ((oc >> 8)  & 0xff);
    uint8_t ob = 0xff - (oc & 0xff);
    return argb(oa, or, og, ob);
}

inline uint32_t color_reverse_rgb(uint32_t oc) {
    uint8_t oa = (oc >> 24) & 0xff;
    uint8_t or = ((oc) & 0xff);
    uint8_t og = ((oc >> 8)  & 0xff);
    uint8_t ob = ((oc >> 16)  & 0xff);
    return argb(oa, or, og, ob);
}

#define GRAPH_MEM_ALIGN 64
#define GRAPH_SHM_ALIGN 64u

static void* aligned_malloc(uint32_t size, uint32_t alignment) {
    // Check if alignment is a power of 2
    if ((alignment & (alignment - 1)) != 0) {
        return NULL; // Alignment must be a power of 2
    }
    // Calculate extra space needed (alignment offset + storing original pointer)
    uint32_t extra = alignment - 1 + sizeof(void*);
    void* raw_ptr = malloc(size + extra);
    if (!raw_ptr) return NULL;
    // Calculate aligned address
    ewokos_addr_t aligned_addr = (ewokos_addr_t)raw_ptr + sizeof(void*);
    aligned_addr = (aligned_addr + (ewokos_addr_t)alignment - 1) &
            ~((ewokos_addr_t)alignment - 1);
    // Save original pointer for free
    *((void**)aligned_addr - 1) = raw_ptr;
    return (void*)aligned_addr;
}

// Corresponding free function
static void aligned_free(void* ptr) {
    if (ptr) {
        // Get original pointer and free
        void* raw_ptr = *((void**)ptr - 1);
        free(raw_ptr);
    }
}

inline void graph_init(graph_t* g, const uint32_t* buffer, int32_t w, int32_t h) {
    if(w <= 0 || h <= 0 || g == NULL)
        return;

    memset(g, 0, sizeof(graph_t));
    g->w = w;
    g->h = h;
    g->shm_id = -1;
    if(buffer != NULL) {
        g->buffer = (uint32_t*)buffer;
        g->need_free = false;
    }
    else {
        g->buffer = (uint32_t*)aligned_malloc(w*h*4, GRAPH_MEM_ALIGN);
        g->need_free = true;
    }
    memset(&g->clip, 0, sizeof(grect_t));
}

void graph_set_clip(graph_t* g, int x, int y, int w, int h) {
    grect_t r = {x, y, w, h};
    g->clip.x = 0;
    g->clip.y = 0;
    g->clip.w = g->w;
    g->clip.h = g->h;
    grect_insect(&r, &g->clip);
}

void graph_unset_clip(graph_t* g) {
    memset(&g->clip, 0, sizeof(grect_t));
}

graph_t* graph_new(uint32_t* buffer, int32_t w, int32_t h) {
    if(w <= 0 || h <= 0)
        return NULL;

    graph_t* ret = (graph_t*)aligned_malloc(sizeof(graph_t), GRAPH_MEM_ALIGN);
    if(ret != NULL)
        graph_init(ret, buffer, w, h);
    return ret;
}

/* shm canvases: keyed 0666 segments because /dev/g2d is an unrelated
   process and cannot map IPC_PRIVATE (family-only) segments. a fresh key
   per allocation, created with IPC_EXCL: without EXCL shmget() would
   return an existing keyed segment WITHOUT resizing it. the kernel frees
   the segment once every attached process has detached. */
static uint32_t _graph_shm_seq = 0;


/* allocate a graph whose pixel buffer lives in a freshly created,
   process-unique keyed shm segment so it can be shared with the g2d
   device process with zero copy. a new key is tried on every loop
   iteration (pid + sequence counter) because IPC_EXCL makes shmget()
   fail when the key already exists. every shm segment is physically
   contiguous and device-reachable, so any canvas can ride the hardware
   g2d paths. */

/* NOCACHE is only warranted when a hardware 2d server actually exists:
   g2dd registers /dev/g2d only after bsp_g2d_init() succeeds, and it is
   launched before xserverd/apps in init.rd, so the node's presence is a
   stable per-boot fact. On boards without g2dd (e.g. Pi3A) the canvas is
   CPU-only: a NOCACHE mapping there drops read bandwidth several-fold
   (uncached DRAM reads, no prefetch) and stalls the whole software
   render/composite path, so keep such canvases cacheable WRBACK. */
static int graph_shm_nocache(void) {
    static int cached = -1;
    if(cached < 0) {
        cached = 0;
        if(access("/dev/g2d", F_OK) == 0) {
            uint32_t ver = 0;
            /* only a hardware 2d engine needs uncontended non-cacheable
               canvases; a software/NEON backend runs on the cpu and gains
               from cached mappings. Backends that do their own cache
               maintenance around accelerator access (Orin GA10B/VIC) opt
               out of NOCACHE and keep canvases cacheable for fast CPU
               compositing. */
            if(g2d_get_version(&ver) == 0 && ver != 0) {
                int cacheable = 0;
                if(g2d_get_canvas_cacheable(&cacheable) == 0 && cacheable == 1)
                    cached = 0;
                else
                    cached = 1;
            }
        }
    }
    return cached;
}

graph_t* graph_new_shm(int32_t w, int32_t h) {
    graph_t* ret;
    uint32_t* pixels = NULL;
    int shm_id = -1;
    uint64_t bytes64;
    uint64_t alloc64;
    int size;

    if(w <= 0 || h <= 0) {
        slog("graph_new_shm: bad geometry %dx%d\n", (int)w, (int)h);
        return NULL;
    }

    /* the graph_t header itself is heap-allocated (aligned so it can
       safely host simd ops); only the pixels go into shm */
    ret = (graph_t*)aligned_malloc(sizeof(graph_t), GRAPH_MEM_ALIGN);
    if(ret == NULL) {
        slog("graph_new_shm: header alloc failed for %dx%d\n", (int)w, (int)h);
        return NULL;
    }
    memset(ret, 0, sizeof(graph_t));

    /* the pixel buffer IS a keyed shm canvas shared with /dev/g2d,
       the id is kept in the graph so g2d ops can use it directly */
    bytes64 = (uint64_t)(uint32_t)w * (uint32_t)h * sizeof(uint32_t);
    alloc64 = (bytes64 + GRAPH_SHM_ALIGN - 1u) &
            ~((uint64_t)GRAPH_SHM_ALIGN - 1u);
    /* shmget takes an int byte count on this platform.  Reject overflow
       before the cast so a giant graph cannot wrap into a tiny segment. */
    if(bytes64 == 0 || alloc64 > (uint64_t)INT_MAX) {
        slog("graph_new_shm: %dx%d needs %llu bytes, too large for shmget\n",
                (int)w, (int)h, (unsigned long long)alloc64);
        aligned_free(ret);
        return NULL;
    }
    size = (int)alloc64;
    /* up to 16 attempts: IPC_EXCL fails on key collisions, so bump the
       sequence counter and retry with a fresh key */
    for(int32_t i = 0; i < 4 && shm_id <= 0; i++) {
        key_t key = (key_t)(0x47525030u + (((uint32_t)getpid() & 0xffffu) << 16) +
                (_graph_shm_seq & 0xffffu));
        _graph_shm_seq++;
        /* NOCACHE only when a real g2d server exists; CPU-only boards
           keep the canvas cacheable (see graph_shm_nocache above) */
        shm_id = shmget(key, (int)size, 0666 | IPC_CREAT | IPC_EXCL |
                (graph_shm_nocache() ? SHM_NOCACHE : 0));
    }

    if(shm_id <= 0) {
        slog("graph_new_shm: shmget failed for %dx%d (%d bytes) - "
             "a window with no frame canvas is never composited\n",
                (int)w, (int)h, size);
        aligned_free(ret);
        return NULL;
    }

    /* attach the segment into this process so the pixels are also
       directly readable/writable by the cpu */
    pixels = (uint32_t*)shmat(shm_id, 0, 0);
    if(pixels == (void*)-1) {
        slog("graph_new_shm: shmat failed for %dx%d (shm_id=%d)\n",
                (int)w, (int)h, shm_id);
        /* destroy the never-attached segment (IPC_RMID is a no-op when
           somebody else managed to attach it in the meantime) */
        shmctl(shm_id, IPC_RMID, NULL);
        aligned_free(ret);
        return NULL;
    }
    /* Shared mappings are normally page aligned.  Keep the contract
       explicit: every contiguous canvas handed to a GPU starts on a
       64-byte boundary. */
    if((((ewokos_addr_t)pixels) & (GRAPH_SHM_ALIGN - 1u)) != 0) {
        shmdt(pixels);
        shmctl(shm_id, IPC_RMID, NULL);
        aligned_free(ret);
        return NULL;
    }

    graph_init(ret, pixels, w, h);
    ret->shm_id = shm_id;
    ret->need_free = true; /* graph_free owns the shm canvas */
    return ret;
}

graph_t* graph_dup(graph_t* g) {
    if(g == NULL || g->buffer == NULL)
        return NULL;

    /* an shm-backed graph dups into its own shm canvas so the copy
       stays usable by g2d ops, zero copy like the source */
    graph_t* ret;
    if(g->shm_id > 0) {
        ret = graph_new_shm(g->w, g->h);
        if(ret == NULL)
            return NULL;
    }
    else {
        ret = graph_new(NULL, g->w, g->h);
        if(ret == NULL)
            return NULL;
    }
    /* graph_init/graph_new_shm can leave buffer NULL if the pixel
       allocation fails */
    if(ret->buffer == NULL) {
        graph_free(ret);
        return NULL;
    }
    memcpy(ret->buffer, g->buffer, g->w*g->h*4);
    return ret;
}

void graph_free(graph_t* g) {
    if(g == NULL)
        return;

    if(g->need_free) {
        if(g->shm_id > 0) {
            if(g->buffer != NULL)
                shmdt(g->buffer);
        }
        else if(g->buffer != NULL)
            aligned_free(g->buffer);
    }
    aligned_free(g);
}

void graph_clear(graph_t* g, uint32_t color) {
    if(g == NULL)
        return;
    if(g->w == 0 || g->h == 0)
        return;
    if(graph_g2d_avaliable(g) == 0 &&
            graph_clean_g2d(g, 0, 0, g->w, g->h, color) == 0)
        return;
    int32_t i = 0;
    int32_t sz = g->w * 4;
    while(i<g->w) {
        g->buffer[i] = color;
        ++i;
    }
    char* p = (char*)g->buffer;
    for(i=1; i<g->h; ++i) {
        memcpy(p+(i*sz), p, sz);
    }
}

void graph_reverse(graph_t* g) {
    if(g == NULL)
        return;
    for(int32_t i=0; i < g->w*g->h; i++) {
        g->buffer[i] = color_reverse(g->buffer[i]);
    }
}

void graph_reverse_rgb(graph_t* g) {
    if(g == NULL)
        return;
    for(int32_t i=0; i < g->w*g->h; i++) {
        g->buffer[i] = color_reverse_rgb(g->buffer[i]);
    }
}

void graph_gray(graph_t* g) {
    if(g == NULL)
        return;
    for(int32_t i=0; i < g->w*g->h; i++) {
        g->buffer[i] = color_gray(g->buffer[i]);
    }
}

#ifdef __cplusplus
}
#endif
