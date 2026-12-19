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

#endif
