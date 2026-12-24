/* Host-only test. From the repository root:
 * cc -std=c99 -Wall -Wextra -Werror -Ikernel/kernel/include/kernel \
 *    porting.qemu/test_ipc_budget.c -o /tmp/test_ipc_budget && /tmp/test_ipc_budget
 */
#include <assert.h>
#include <stdio.h>
#include <stdint.h>
#include "mailbox_budget.h"

/* Every sample except the last is a single counter tick. Compute expected
 * consumption from the total elapsed ticks independently of the carry. */
static void partition(uint32_t hz, uint32_t ticks, uint32_t quota) {
    uint32_t remaining = quota, fraction = 0, charged = 0;
    for(uint32_t i=0; i<ticks; i++) {
        uint64_t expected = (uint64_t)(i+1) * 1000000 / hz;
        if(expected > quota) expected = quota;
        charged += mailbox_debit(&remaining, &fraction, 1, hz);
        assert(charged == expected && remaining == quota - expected);
        assert(fraction < hz);
        assert(remaining || !fraction);
        assert(!mailbox_debit(&remaining, &fraction, 0, hz));
    }
    uint64_t final = ((uint64_t)ticks * 1000000 + hz-1) / hz;
    if(final > quota) final = quota;
    charged += mailbox_settle(&remaining, &fraction);
    assert(charged == final && remaining == quota - final);
    assert(!fraction && !mailbox_settle(&remaining, &fraction));

    /* One uninterrupted run must have exactly the same cost. */
    remaining = quota;
    charged = mailbox_debit(&remaining, &fraction, ticks, hz);
    charged += mailbox_settle(&remaining, &fraction);
    assert(charged == final && remaining == quota - final && !fraction);
}

int main(void) {
    const uint32_t hz = 24000000;
    uint32_t remaining = 1, fraction = 0;
    /* Check the strict scheduling boundary against the carried fraction. */
    assert(!mailbox_debit(&remaining, &fraction, 22, hz));
    assert(mailbox_spent(remaining, fraction, 1, hz) < hz);
    assert(mailbox_spent(remaining, fraction, 2, hz) == hz);
    assert(mailbox_debit(&remaining, &fraction, 2, hz) == 1);
    assert(!remaining && !fraction);
    partition(hz, 0, 10000);
    partition(hz, 1, 10000);
    partition(hz, 23, 1);
    partition(hz, 24, 2);
    partition(hz, 25, 2);
    partition(62500000, 125, 3);
    partition(62500000, 626, 10);
    partition(1000000000, 999, 10000);
    partition(1000000000, 1001, 10000);
    partition(UINT32_MAX, 9000, 10000);

    remaining = 10000;
    assert(mailbox_debit(&remaining, &fraction, UINT64_MAX, UINT32_MAX) == 10000);
    assert(!remaining && !fraction);
    puts("ipc_budget: sub-microsecond charging, settlement and saturation PASS");
    return 0;
}
