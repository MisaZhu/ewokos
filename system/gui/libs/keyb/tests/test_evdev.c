/* Host regression for the actual keyboard state machine.
 * From system/gui/libs/keyb run:
 * cc -std=c11 -Wall -Wextra -Werror -Iinclude \
 *   -I../../../basic/libc/libewoksys/ewoksys/include \
 *   tests/test_evdev.c src/keyb.c -o /tmp/ew-keyb-test && /tmp/ew-keyb-test
 */
#include <assert.h>
#include <stdio.h>
#include <unistd.h>
#include <keyb/keyb.h>
#include <ewoksys/kernel_tic.h>

/* Advance the state machine deterministically, independent of host load. */
static uint64_t now_ms;
uint64_t kernel_tic_ms(int zone) {
    assert(zone == 0);
    return now_ms;
}

int main(void) {
    int fd[2];
    assert(pipe(fd) == 0);
    keyb_evt_t ev[KEYB_EVT_MAX] = {0};
    uint8_t code[KEYB_EVT_MAX] = {0};
    /* Both keys translate to 'p' in the virtio console keymap. */
    const uint8_t both[] = {'p', 25, 'p', 59};
    const uint8_t *f1 = both + 2;
    assert(write(fd[1], both, 4) == 4);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 2);
    assert(code[0] == 25 && code[1] == 59);
    assert(ev[0].state == KEYB_STATE_PRESS && ev[1].state == KEYB_STATE_PRESS);
    assert(ev[0].key == 'p' && ev[1].key == 'p');

    assert(write(fd[1], f1, 2) == 2);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 1);
    assert(code[0] == 25 && ev[0].state == KEYB_STATE_RELEASE);

    now_ms = 500;
    assert(write(fd[1], f1, 2) == 2);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 0);
    now_ms = 900;
    assert(write(fd[1], f1, 2) == 2);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 1);
    /* Legacy repeat remains visible to XIM, with no physical transition. */
    assert(ev[0].state == KEYB_STATE_PRESS && ev[0].key == 'p' && code[0] == 0);
    close(fd[1]);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 1);
    assert(code[0] == 59 && ev[0].state == KEYB_STATE_RELEASE);
    assert(keyb_read_evdev(fd[0], ev, KEYB_EVT_MAX, code) == 0);
    close(fd[0]);
    puts("PASS: P/F1 collision, repeat suppression and physical release");
    return 0;
}
