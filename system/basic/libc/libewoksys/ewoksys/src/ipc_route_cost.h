#ifndef EWOKSYS_IPC_ROUTE_COST_H
#define EWOKSYS_IPC_ROUTE_COST_H

#include <stdint.h>

/* Internal state per connection generation, direction, staging mode and
 * size class. Route 0 is legacy, route 1 is negotiated. */
typedef struct {
    uint32_t generation;
    uint32_t mean[2], excess[2]; /* eighths of a microsecond */
    uint8_t samples[2], attempts, prefer;
} route_cost_t;

static inline unsigned route_choice(route_cost_t* c, uint32_t generation, unsigned initial) {
    if(c->generation != generation)
        *c = (route_cost_t){.generation = generation, .prefer = initial};
    unsigned choice = c->prefer;
    /* Learn from a single real request, never a synthetic duplicate write.
     * The byte counter wraps on a multiple of the probe interval. */
    c->attempts++;
    if(c->samples[choice] >= 4 && (c->samples[!choice] < 4 || !(c->attempts % 32)))
        return !choice;
    return choice;
}

static inline void route_observe(route_cost_t* c, uint32_t generation, unsigned i, uint32_t us) {
    if(c->generation != generation || !us || us > 1000000)
        return;
    /* Penalize only delays above the previous mean. Both EWMAs have
     * weight 1/8. Fixed point allows even a small penalty to decay to
     * zero. Scores stay <= 16,000,000 before the margin comparison. */
    uint32_t sample = us * 8;
    uint32_t mean = c->samples[i] ? c->mean[i] : sample;
    uint32_t extra = sample > mean ? sample - mean : 0;
    c->mean[i] = (7 * mean + sample + 4) / 8;
    c->excess[i] = (7 * c->excess[i] + extra) / 8;
    if(c->samples[i] < 4)
        c->samples[i]++;
    if(c->samples[0] >= 4 && c->samples[1] >= 4) {
        unsigned old = c->prefer;
        uint32_t current = c->mean[old] + c->excess[old];
        uint32_t other = c->mean[!old] + c->excess[!old];
        if(other * 8 < current * 7)
            c->prefer = !old;
    }
}

/* Synchronous staged file reads only. Keep the last three steady-state
 * latencies per route. One registration or migration spike must not
 * determine the choice for an entire connection. */
typedef struct {
    uint32_t generation, size, ns[2][3];
    uint8_t path, prefer, warm, left;
} region_cost_t;

static inline unsigned region_choice(region_cost_t* c, uint32_t generation, uint32_t size) {
    if(c->generation != generation || c->size != size)
        *c = (region_cost_t){.generation = generation, .size = size, .warm = 1, .left = 3};
    return c->path;
}

/* Back off on failed registration/submission. Stale completions cannot
 * reset another connection or transfer size. */
static inline void region_reset(region_cost_t* c, uint32_t generation, uint32_t size) {
    if(c->generation == generation && c->size == size)
        *c = (region_cost_t){.generation = generation, .size = size, .left = 64};
}

/* The first eight requests include registration and let the opted-in
 * reader reach the kernel's placement threshold. A new mapping needs
 * a fresh window even when the previous one was already preferred. */
static inline void region_cold(region_cost_t* c, uint32_t generation, uint32_t size) {
    if(c->generation == generation && c->size == size && c->path) {
        c->prefer = 0;
        c->warm = 8;
        c->left = 3;
    }
}

static inline uint32_t region_median(const uint32_t ns[3]) {
    uint32_t lo = ns[0] < ns[1] ? ns[0] : ns[1];
    uint32_t hi = ns[0] > ns[1] ? ns[0] : ns[1];
    return ns[2] < lo ? lo : ns[2] > hi ? hi : ns[2];
}

static inline void region_observe(region_cost_t* c, uint32_t generation, uint32_t size,
                                  unsigned path, uint32_t ns) {
    if(c->generation != generation || c->size != size || path != c->path ||
            !c->left || !ns || ns > 1000000000u)
        return;
    if(c->warm) {
        --c->warm;
        return;
    }
    uint32_t* v = c->ns[path];
    v[0] = v[1];
    v[1] = v[2];
    v[2] = ns;
    --c->left;
    if(path && c->prefer) {
        /* A stale baseline can make a change in CPU load look like a
         * Region regression. Refresh SHM before abandoning the mapping.
         * Require a full slow window for modest drift, but act on two
         * severe delays immediately. */
        uint32_t shm = region_median(c->ns[0]);
        uint32_t limit = shm * 9ull / 8;
        if(c->left && region_median(v) <= 2u * shm &&
                (v[0] <= limit || v[1] <= limit || v[2] <= limit))
            return;
        c->path = 0;
        c->left = 3;
        return;
    }
    if(c->left) return;
    if(!path && !c->prefer) {
        c->path = 1;
        /* A live registration only needs the placement pair before
         * sampling. A miss in acquire_region restarts the full warmup. */
        c->warm = c->ns[1][2] ? 2 : 8;
        c->left = 3;
        return;
    }
    uint32_t shm = region_median(c->ns[0]);
    uint32_t reg = region_median(c->ns[1]);
    c->prefer = c->path = c->prefer ? reg <= shm * 9ull / 8 : reg < shm;
    /* Reduce the rate of cross-transport probes on long streams. */
    c->left = c->prefer ? 128 : 64;
}

#endif
