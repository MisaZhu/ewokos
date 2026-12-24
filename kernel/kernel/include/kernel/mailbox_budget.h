#ifndef EWOK_KERNEL_MAILBOX_BUDGET_H
#define EWOK_KERNEL_MAILBOX_BUDGET_H
#include <stdint.h>

/* Elapsed time in millionths of a counter tick. Fraction is the carry
 * after division by the 32-bit counter frequency. Credit is at most 10 ms,
 * so a one-second stall always exhausts it. Saturate before multiplying. */
static inline uint64_t mailbox_spent(uint32_t remaining, uint32_t fraction,
                                     uint64_t delta, uint64_t hz) {
    return delta >= hz ? (uint64_t)remaining * hz : delta * 1000000 + fraction;
}

/* Return the number of whole microseconds consumed since the last sample. */
static inline uint32_t mailbox_debit(uint32_t* remaining, uint32_t* fraction,
                                     uint64_t delta, uint64_t hz) {
    uint64_t spent = mailbox_spent(*remaining, *fraction, delta, hz);
    uint64_t used = spent / hz;
    if(used > *remaining) used = *remaining;
    *remaining -= used;
    *fraction = *remaining ? spent % hz : 0;
    return used;
}

/* A refund can only return whole microseconds. Round once at retirement. */
static inline uint32_t mailbox_settle(uint32_t* remaining, uint32_t* fraction) {
    if(!*fraction || !*remaining) return 0;
    *fraction = 0;
    --*remaining;
    return 1;
}
#endif
