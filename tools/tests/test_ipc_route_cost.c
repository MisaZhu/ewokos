/* cc -std=c99 tools/tests/test_ipc_route_cost.c -o /tmp/route-cost && /tmp/route-cost */
#include <assert.h>
#include "../../system/basic/libc/libewoksys/ewoksys/src/ipc_route_cost.h"

int main(void) {
    route_cost_t c = {0};
    for(unsigned n = 1; n <= 512; n++) {
        unsigned path = route_choice(&c, 1, 1);
        /* Warm both routes, retain a 10% slower preferred route, then
         * probe every 32nd selection even across counter wrap. */
        assert(path == !((n >= 5 && n <= 8) || n % 32 == 0));
        route_observe(&c, 1, path, path ? 100 : 90);
    }
    /* From equal baselines a 60 us spike lifts the mean to 107.5,
     * below the switch threshold. Adding the excess raises it to 115. */
    assert(route_choice(&c, 2, 1) == 1);
    assert(!c.samples[0] && !c.samples[1] && c.attempts == 1);
    route_observe(&c, 1, 0, 200);
    route_observe(&c, 2, 0, 1000001);
    assert(!c.samples[0]);
    for(unsigned i = 0; i < 4; i++) {
        route_observe(&c, 2, 1, 100);
        route_observe(&c, 2, 0, 100);
    }
    assert(c.prefer == 1);
    route_observe(&c, 2, 1, 160);
    assert(c.mean[1] == 860 && c.excess[1] == 60 && c.prefer == 0);
    for(unsigned n = 0; n < 64; n++)
        route_observe(&c, 2, 1, 50);
    assert(c.prefer == 1 && c.excess[1] == 0);
    return 0;
}
