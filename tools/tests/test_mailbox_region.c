#include <assert.h>
#include "../../kernel/kernel/include/kernel/mailbox_region.h"

int main(void) {
    mailbox_region_hint_t h = {0};
    /* Changing clients or cores and intervening packets break a pair. */
    assert(!mailbox_region_pair(&h, 1, 0, true));
    assert(!mailbox_region_pair(&h, 2, 0, true));
    assert(!mailbox_region_pair(&h, 2, 1, true));
    assert(!mailbox_region_pair(&h, 0, 0, false));
    assert(!mailbox_region_pair(&h, 2, 1, true));
    assert(!mailbox_region_pair(&h, 0, 0, true));
    assert(!mailbox_region_pair(&h, 2, 1, true));
    assert(mailbox_region_pair(&h, 2, 1, true));
    /* Load veto consumes the pair but does not impose the migration hold. */
    assert(!mailbox_region_pair(&h, 2, 1, true));
    assert(mailbox_region_pair(&h, 2, 1, true));
    mailbox_region_moved(&h);
    for(unsigned i = 0; i < 7; ++i) {
        assert(!mailbox_region_pair(&h, 0, 0, false));
        assert(!mailbox_region_pair(&h, 3, 0, true));
    }
    assert(mailbox_region_pair(&h, 3, 0, true));
    return 0;
}
