#ifndef KERNEL_MAILBOX_REGION_H
#define KERNEL_MAILBOX_REGION_H
#include <stdint.h>
#include <stdbool.h>

/* Connection IDs are nonzero and never recycled during a boot. */
typedef struct {
    uint32_t conn, core, hold;
} mailbox_region_hint_t;

/* Count only synchronous Region calls towards the hold. A local request,
 * another packet or contention interrupts a remote pair (conn == 0). */
static inline bool mailbox_region_pair(mailbox_region_hint_t* hint,
        uint32_t conn, uint32_t core, bool sync) {
    if(hint->hold) {
        if(sync) --hint->hold;
        return false;
    }
    if(conn && hint->conn == conn && hint->core == core) {
        hint->conn = 0;
        return true;
    }
    hint->conn = conn;
    hint->core = core;
    return false;
}

/* After a move, wait six calls before collecting the next pair. This
 * retains the old minimum of eight synchronous calls between moves. */
static inline void mailbox_region_moved(mailbox_region_hint_t* hint) {
    hint->conn = 0;
    hint->hold = 6;
}
#endif
