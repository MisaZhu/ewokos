#ifndef NSH_FRAME_CLOCK_H
#define NSH_FRAME_CLOCK_H

#include <stdbool.h>
#include <stdint.h>

/* Absolute monotonic deadlines avoid accumulating wake-up latency on each
 * frame. Skip elapsed slots after a stall, without issuing catch-up bursts. */
static inline bool nsh_frame_due(uint64_t *deadline, uint64_t now) {
    const uint64_t period = 16666667;
    if (*deadline > now) return false;
    if (*deadline == 0) *deadline = now;
    *deadline += (1 + (now - *deadline) / period) * period;
    return true;
}

/* Round up so an early wake cannot turn the final fraction into a spin. */
static inline uint32_t nsh_frame_wait(uint64_t deadline, uint64_t now) {
    return deadline > now ? (uint32_t)((deadline - now + 999) / 1000) : 0;
}

#endif
