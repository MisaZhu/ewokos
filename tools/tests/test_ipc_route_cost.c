/* cc -std=c99 tools/tests/test_ipc_route_cost.c -o /tmp/route-cost && /tmp/route-cost */
#include <assert.h>
#include "../../system/basic/libc/libewoksys/ewoksys/src/ipc_route_cost.h"

static void observe(region_cost_t* c, unsigned path, uint32_t ns, unsigned times) {
    for(unsigned i=0; i<times; ++i) {
        assert(region_choice(c, 1, 32768) == path);
        region_observe(c, 1, 32768, path, ns);
    }
}

static void region_test(void) {
    region_cost_t c = {0};
    observe(&c, 0, 900000, 1);
    observe(&c, 0, 6900, 3);
    observe(&c, 1, 45000, 8);
    observe(&c, 1, 6400, 2);
    observe(&c, 1, 990000, 1);
    assert(c.prefer == 1);
    /* 128 steady calls then three SHM refreshes. The difference is
     * within hysteresis, so a noisy comparison retains Region. */
    observe(&c, 1, 6400, 128);
    observe(&c, 0, 6200, 3);
    assert(c.prefer == 1);
    /* Two moderate spikes must not trigger a route change. Three
     * sustained ones refresh SHM, which has also slowed down. */
    observe(&c, 1, 9000, 2);
    observe(&c, 1, 6200, 1);
    observe(&c, 1, 9000, 3);
    observe(&c, 0, 9500, 3);
    assert(c.prefer == 1 && c.left == 128);
    observe(&c, 1, 30000, 2);
    observe(&c, 0, 6800, 3);
    assert(!c.prefer && c.left == 64);
    observe(&c, 0, 6800, 64);
    /* An existing mapping only spends two calls on placement. */
    assert(c.warm == 2);
    observe(&c, 1, 22000, 5);
    observe(&c, 0, 6800, 64);
    observe(&c, 1, 22000, 2);
    observe(&c, 1, 5000, 3);
    assert(c.prefer == 1);
    region_cold(&c, 1, 32768);
    observe(&c, 1, 30000, 8);
    observe(&c, 1, 5600, 3);
    assert(c.prefer == 1);
    region_reset(&c, 1, 32768);
    observe(&c, 0, 1000000000u, 64);
    observe(&c, 1, 990000000u, 11);
    assert(c.prefer == 1);
    assert(!region_choice(&c, 1, 20000));
    region_observe(&c, 1, 32768, 0, 2000);
    assert(!region_choice(&c, 2, 20000));
    region_reset(&c, 1, 20000);
    region_observe(&c, 1, 20000, 0, 2000);
    region_observe(&c, 2, 20000, 1, 2000);
    region_observe(&c, 2, 20000, 0, 0);
    region_observe(&c, 2, 20000, 0, 1000000001u);
    assert(c.warm == 1 && c.left == 3 && !c.prefer);
}

int main(void) {
    region_test();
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
