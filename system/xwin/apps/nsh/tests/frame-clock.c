/* cc -std=c99 tests/frame-clock.c -o /tmp/frame-clock && /tmp/frame-clock */
#include "../frame_clock.h"
#include <assert.h>

int main(void) {
    uint64_t deadline = 0, now = 123456789, base = now;
    for (unsigned i = 0; i < 600; i++) {
        assert(nsh_frame_due(&deadline, now));
        assert(deadline == base + (i + 1) * 16666667ULL);
        now += 3172331;
        assert(!nsh_frame_due(&deadline, now)); // input woke the event loop
        uint32_t wait = nsh_frame_wait(deadline, now);
        assert(wait > 0 && wait <= 16667);
        now += wait * 1000ULL + (i % 7) * 155000; // kernel wake jitter
    }
    assert(now - base < 10001000000ULL);
    now += 500000000;
    assert(nsh_frame_wait(deadline, now) == 0);
    assert(nsh_frame_due(&deadline, now));
    assert(!nsh_frame_due(&deadline, now));
    assert(nsh_frame_wait(deadline, now) <= 16667);
    assert(nsh_frame_wait(deadline, deadline - 1) == 1);
    return 0;
}
