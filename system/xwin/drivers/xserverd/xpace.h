#pragma once
#include <stdint.h>
#include <stdbool.h>

/* Retry a handoff collision within this slot. Never sample the handoff
 * buffer mid-copy and never sleep with the X lock held. A retry is a new
 * server iteration (IPC stays live), but not another display period. */
typedef struct {
    uint64_t target;
    uint32_t period, retries;
} xpace_t;

static inline uint32_t xpace_next(xpace_t* p, uint64_t start, uint64_t end,
                                  uint32_t period, bool collision) {
    if (!period) period=1;
    if (!p->target || period!=p->period || start+period<p->target) {
        p->target=start;
        p->period=period;
        p->retries=0;
    }
    /* A producer finishing just after the third 1 ms poll used to
     * miss the entire slot. Back off twice rather than busy polling.
     * Keep the original half-slot bound, including on fast displays. */
    uint32_t retry_us = p->retries < 2 ? 1000 : 2000;
    if (collision && p->retries<4 && end+retry_us<p->target+period/2) {
        ++p->retries;
        return retry_us;
    }
    p->retries=0;
    p->target+=period;
    if (p->target<=end) {
        /* Start one frame immediately, but discard all other elapsed slots.
         * Retain the original phase even after a slow desktop repaint. */
        p->target+=((end-p->target)/period)*period;
        return 0;
    }
    return (uint32_t)(p->target-end);
}

/* One idle sleep normally, one millisecond probes after discrete
 * input only until the original deadline. */
static inline uint32_t xpace_wait(uint32_t remaining, bool probing) {
    return probing && remaining>1000 ? 1000 : remaining;
}
