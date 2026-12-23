#include <assert.h>
#include <stdbool.h>
#include <string.h>
#include <hid/hid_defs.h>

static uint8_t last[HID_KEYBOARD_EVENT_SIZE];
static int events;

static bool hid_dispatch_evt(uint8_t id, const uint8_t* report, uint8_t len) {
    assert(id == HID_REPORT_ID_KEYBOARD && len == sizeof(last));
    memcpy(last, report, len);
    events++;
    return true;
}
#include "../keyboard_snapshot.h"

int main(void) {
    const uint8_t held[8] = {2, 0, 4};
    const uint8_t up[8] = {0};
    assert(keyboard_dispatch(1, held));
    assert(!keyboard_dispatch(2, up));
    keyboard_detach(2);
    assert(events == 1 && last[2] == 4);
    keyboard_detach(1);
    assert(events == 2 && !memcmp(last, up, sizeof(last)));
    keyboard_detach(1);
    assert(events == 2);
    keyboard_dispatch(1, held);
    keyboard_dispatch(2, held);
    keyboard_detach(1);
    assert(events == 4 && last[0] == 2);
    keyboard_dispatch(2, up);
    keyboard_detach(2);
    assert(events == 5);
}
