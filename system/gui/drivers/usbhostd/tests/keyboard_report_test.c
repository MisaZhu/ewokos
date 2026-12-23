#include <assert.h>
#include <stdio.h>
#include <hid/hid_report.h>
#include "../keyboard_report.h"

/* Synthetic, not a capture of the Huawei descriptor. One endpoint, one
 * report ID per function. Keyboard ID 7 follows an LED output with ID 6. */
#define KEYS \
    5,1, 9,6, 0xa1,1, 0x85,6, 5,8, 0x75,8, 0x95,1, 0x91,2, \
    0x85,7, 5,7, 0x19,0xe0, 0x29,0xe7, 0x75,1, 0x95,8, 0x81,2, \
    0x19,0, 0x29,0x65, 0x75,8, 0x95,6, 0x81,0, 0xc0
#define MOUSE \
    5,1, 9,2, 0xa1,1, 0x85,1, 9,1, 0xa1,0, 5,9, 0x19,1, 0x29,3, \
    0x75,1, 0x95,3, 0x81,2, 0x75,5, 0x95,1, 0x81,1, 5,1, 9,0x30, \
    9,0x31, 0x15,0x81, 0x25,0x7f, 0x75,8, 0x95,2, 0x81,6, 0xc0, 0xc0
#define PAD \
    5,0xd, 9,5, 0xa1,1, 0x85,3, 9,0x22, 0xa1,2, 9,0x42, 0x75,1, \
    0x95,1, 0x81,2, 0x75,7, 0x81,1, 5,1, 9,0x30, 9,0x31, 0x26,0xff, \
    0x0f, 0x75,0x10, 0x95,2, 0x81,2, 0xc0, 0xc0
#define MEDIA \
    5,0xc, 9,1, 0xa1,1, 0x85,4, 0x75,8, 0x95,1, 0x81,0, 0xc0

static void composite(const uint8_t* d, int len, bool mouse) {
    keyboard_layout_t k;
    touchpad_parser_t pad;
    mouse_parser_t m;
    assert(hid_detect_device_type(d, len) == HID_DEV_TYPE_TOUCHPAD);
    assert(hid_probe_touchpad_report(d, len, &pad) && pad.report_id == 3);
    if (mouse) assert(hid_probe_mouse_report(d, len, &m) && m.report_id == 1);
    assert(keyboard_parse(d, len, &k) && k.id == 7 && k.bytes == 7);
    assert(keyboard_shares_endpoint(&k, pad.report_id));
    assert(!keyboard_boot_fallback(true, true, &k, pad.report_id));
    assert(keyboard_boot_fallback(true, false, &k, pad.report_id));
    assert(keyboard_boot_fallback(true, true, &k, k.id));
    assert(!keyboard_boot_fallback(false, false, &k, pad.report_id));
    if (mouse) assert(keyboard_shares_endpoint(&k, m.report_id));
    assert(!keyboard_shares_endpoint(&k, k.id));
    assert(!keyboard_shares_endpoint(&k, 0));
    uint8_t key[] = {7, 2, 4, 5, 0, 0, 0, 0}, out[8];
    const uint8_t expected[] = {2, 0, 4, 5, 0, 0, 0, 0};
    assert(keyboard_normalize(&k, key, sizeof key, out));
    assert(!memcmp(out, expected, sizeof out));
    assert(!keyboard_normalize(&k, key, sizeof key - 1, out));
    for (unsigned id = 1; id < 7; id++) {
        key[0] = id;
        assert(!keyboard_normalize(&k, key, sizeof key, out));
    }
    const uint8_t release[8] = {7};
    assert(keyboard_normalize(&k, release, sizeof release, out));
    assert(!memcmp(out, (uint8_t[8]){0}, 8));
}

#include "rvn_kb12_test.h"

int main(void) {
    test_rvn();
    const uint8_t cover[] = {KEYS, MEDIA, MOUSE, PAD};
    const uint8_t padkeys[] = {PAD, MEDIA, KEYS};
    const uint8_t other[] = {MOUSE, MEDIA, PAD};
    composite(cover, sizeof cover, true);
    composite(padkeys, sizeof padkeys, false);
    keyboard_layout_t k = keyboard_boot_layout(0);
    uint8_t out[8], boot[8] = {2,0,4,5,6,7,8,9};
    assert(keyboard_normalize(&k, boot, 8, out) && !memcmp(out, boot, 8));
    for (int code = 1; code <= 3; code++) {
        boot[2] = code;
        assert(!keyboard_normalize(&k, boot, 8, out));
    }
    assert(!keyboard_parse(other, sizeof other, &k));
    /* PTP is readable but the keyboard report is not, despite bProtocol=1. */
    const uint8_t broken[] = {PAD, 5,1, 9,6, 0xa1,1, 5,7, 0x75,16, 0x95,1, 0x81,0, 0xc0};
    touchpad_parser_t pad;
    assert(hid_probe_touchpad_report(broken, sizeof broken, &pad));
    bool ok = keyboard_parse(broken, sizeof broken, &k);
    assert(!ok && keyboard_boot_fallback(true, ok, &k, pad.report_id));
    const uint8_t bitmap[] = {
        0x85,9, 5,1, 9,6, 0xa1,1, 5,7, 0x19,0xe0, 0x29,0xe7,
        0x75,1, 0x95,8, 0x81,2, 0x19,4, 0x29,19, 0x95,16, 0x81,2, 0xc0
    };
    for (unsigned n = 0; n < sizeof bitmap; n++) assert(!keyboard_parse(bitmap, n, &k));
    assert(keyboard_parse(bitmap, sizeof bitmap, &k));
    uint8_t bits[] = {9, 0x40, 0x11, 0x80};
    assert(keyboard_normalize(&k, bits, 4, out));
    assert(!memcmp(out, (uint8_t[8]){0x40,0,4,8,19}, 8));
    bits[2] = 0xff;
    assert(keyboard_normalize(&k, bits, 4, out));
    assert(!memcmp(out, (uint8_t[8]){0x40,0,4,5,6,7,8,9}, 8));
    const uint8_t huge[] = {5,1,9,6,0xa1,1,5,7,0x75,8,0x97,255,255,255,255,0x81,0,0xc0};
    assert(!keyboard_parse(huge, sizeof huge, &k));
    puts("USB keyboard boot, composite, touchpad, bitmap and invalid reports passed");
}
