/* cc -std=c99 tools/tests/test_ipc_mailbox_age.c -o /tmp/age && /tmp/age */
#include <assert.h>
#include "../../kernel/kernel/include/kernel/mailbox_age.h"

int main(void) {
    mailbox_age_t age = {0};
    assert(!mailbox_age_check(&age, 8));
    age.horizon = 3;
    assert(mailbox_age_check(&age, 3));
    assert(!mailbox_age_promote(&age, 2, 1, 1, 19201, 19200000));
    assert(!mailbox_age_promote(&age, 1, 2, 1, 19200, 19200000));
    assert(!mailbox_age_promote(&age, 1, 1, 100, 99, 19200000));
    assert(mailbox_age_promote(&age, 1, 1, 1, 19201, 19200000));
    for(unsigned i = 0; i < 3; i++) {
        age.horizon = 2;
        assert(!mailbox_age_check(&age, 2));
    }
    assert(mailbox_age_check(&age, 2));
    assert(mailbox_age_check(&age, 2));
    assert(!mailbox_age_check(&age, 2));
    age.horizon = 100;
    assert(!mailbox_age_check(&age, 1));
    assert(!age.horizon);
    return 0;
}
