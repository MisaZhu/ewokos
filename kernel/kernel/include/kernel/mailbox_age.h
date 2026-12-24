#ifndef KERNEL_MAILBOX_AGE_H
#define KERNEL_MAILBOX_AGE_H
#include <stdint.h>
#include <stdbool.h>

/* Per-core advisory state, never a reference to a task. An exit or migration
 * can leave a stale hint, which expires without further maintenance. */
typedef struct {
    unsigned horizon;
    unsigned cooldown;
} mailbox_age_t;

#define MAILBOX_LOOKAHEAD 8

static inline bool mailbox_age_check(mailbox_age_t* age, unsigned queued) {
    if(queued <= 1)
        age->horizon = 0;
    if(age->cooldown) {
        age->cooldown--;
        return false;
    }
    if(!age->horizon) return false;
    age->horizon--;
    return true;
}

/* Only the first pending mailbox wake may pass ordinary ready work, and
 * only at equal or higher priority (lower numeric value). Allow at most
 * one promotion every four scheduling decisions, even under a flood. */
static inline bool mailbox_age_promote(mailbox_age_t* age, unsigned priority,
        unsigned best_before, uint64_t posted, uint64_t now, uint64_t hz) {
    if(priority > best_before || !posted || now < posted || !hz ||
            now - posted < (hz + 999) / 1000)
        return false;
    age->cooldown = 3;
    return true;
}
#endif
