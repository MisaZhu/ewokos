#ifndef USBHOSTD_KEYBOARD_REPORT_H
#define USBHOSTD_KEYBOARD_REPORT_H

#include <stdbool.h>
#include <string.h>
#include <hid/hid_defs.h>

/* Report protocol keyboards can omit the reserved boot byte, use a bitmap
 * instead of an array, and share their endpoint with unrelated report IDs.
 * Keep the fixed hid_keybd ABI. Offsets exclude the optional ID byte. */
typedef struct {
    uint16_t bit, count;
    uint8_t first;
    bool bitmap;
} keyboard_field_t;

typedef struct {
    uint8_t id, bytes, fields;
    keyboard_field_t field[12];
} keyboard_layout_t;

/* Without distinct nonzero IDs a packet cannot be assigned safely. */
static bool keyboard_shares_endpoint(const keyboard_layout_t* k, uint8_t other) {
    return k->fields && k->id && other && k->id != other;
}

/* A boot keyboard may advertise a digitizer on the very same interface.
 * When Report protocol cannot separate them, select Boot protocol before
 * the touch parser can claim the only interrupt endpoint. */
static bool keyboard_boot_fallback(bool boot_keyboard, bool parsed,
        const keyboard_layout_t* k, uint8_t digitizer_id) {
    return boot_keyboard && (!parsed || !keyboard_shares_endpoint(k, digitizer_id));
}

static bool keyboard_parse(const uint8_t* d, int len, keyboard_layout_t* result) {
    struct globals {
        uint32_t page, size, count;
        uint8_t id;
    } g = {0}, stack[4];
    int sp = 0, depth = 0;
    uint16_t bits[256] = {0};
    uint32_t usage = 0, lo = 0, hi = 0;
    bool keyboard = false, range = false, keys = false;
    keyboard_layout_t k = {0};

    for (int pos = 0; pos < len;) {
        uint8_t item = d[pos++];
        int size = item & 3;
        if (size == 3) size = 4;
        if (item == 0xfe || size > len - pos) return false;
        uint32_t v = 0;
        for (int i = 0; i < size; i++) v |= (uint32_t)d[pos++] << (8*i);
        switch (item & 0xfc) {
        case 0x04: g.page = v; break;
        case 0x74: g.size = v; break;
        case 0x94: g.count = v; break;
        case 0x84:
            if (!v || v > 255) return false;
            g.id = (uint8_t)v;
            break;
        case 0xa4:
            if (sp == 4) return false;
            stack[sp++] = g;
            break;
        case 0xb4:
            if (!sp) return false;
            g = stack[--sp];
            break;
        case 0x08: usage = v; break;
        case 0x18: lo = v; range = true; break;
        case 0x28: hi = v; break;
        case 0xa0:
            if (depth++ == 0)
                keyboard = v == 1 && g.page == HID_USAGE_PAGE_GENERIC_DESKTOP &&
                        usage == HID_USAGE_KEYBOARD;
            break;
        case 0xc0:
            if (!depth) return false;
            if (--depth == 0) keyboard = false;
            break;
        case 0x80: { /* Input only. Output LEDs and Features have separate offsets. */
            unsigned bit = bits[g.id];
            unsigned limit = (HID_MAX_REPORT - !!g.id) * 8;
            if (!g.size || !g.count || g.count > (limit - bit) / g.size) return false;
            bits[g.id] += g.count * g.size;
            if (!keyboard || g.page != 7 || (v & 1)) break;
            if (k.fields && k.id != g.id) break;
            if (k.fields == sizeof(k.field) / sizeof(k.field[0])) return false;
            bool bitmap = (v & 2) != 0;
            uint32_t first = range ? lo : usage;
            if (bitmap) {
                if (g.size != 1 || first > 255 || g.count > 256 - first ||
                        (range ? hi < first + g.count - 1 : g.count != 1)) return false;
                if (first < 0xe0 && first + g.count > 4) keys = true;
            }
            else {
                if (g.size != 8) return false;
                keys = true;
            }
            k.id = g.id;
            k.field[k.fields++] = (keyboard_field_t){bit, g.count, first, bitmap};
            break;
        }
        }
        if (!(item & 0x0c)) { /* Local usages last exactly one main item. */
            usage = lo = hi = 0;
            range = false;
        }
    }
    if (!keys || depth || sp) return false;
    k.bytes = (bits[k.id] + 7) / 8;
    *result = k;
    return true;
}

/* Return false for a different collection, a truncated transfer or an
 * indeterminate key state. In each case preserve the last valid snapshot. */
static bool keyboard_normalize(const keyboard_layout_t* k, const uint8_t* src,
        int len, uint8_t* out) {
    if (len <= 0 || len > HID_MAX_REPORT) return false;
    if (k->id) {
        if (*src++ != k->id) return false;
        len--;
    }
    if (len < k->bytes) return false;
    memset(out, 0, HID_KEYBOARD_EVENT_SIZE);
    int end = HID_KEYBOARD_FIRST_KEY_IDX;
    for (int i = 0; i < k->fields; ++i) {
        const keyboard_field_t* f = &k->field[i];
        for (unsigned j = 0; j < f->count; ++j) {
            unsigned bit = f->bit + j * (f->bitmap ? 1 : 8);
            unsigned key = src[bit / 8] >> (bit % 8);
            if (f->bitmap) {
                if (!(key & 1)) continue;
                key = f->first + j;
            }
            else if (bit % 8) {
                key |= (src[bit / 8 + 1] << (8 - bit % 8)) & 255;
            }
            if (!key) continue;
            if (key <= 3) return false; /* ErrorRollOver / POSTFail / ErrorUndefined */
            if (key >= 0xe0 && key <= 0xe7) {
                out[0] |= 1U << (key - 0xe0);
                continue;
            }
            int n = HID_KEYBOARD_FIRST_KEY_IDX;
            while (n < end && out[n] != key) n++;
            if (n == end && end < HID_KEYBOARD_EVENT_SIZE) out[end++] = key;
        }
    }
    return true;
}

static keyboard_layout_t keyboard_boot_layout(uint8_t id) {
    return (keyboard_layout_t){id, HID_KEYBOARD_REPORT_SIZE, 2,
        {{0, 8, 0xe0, true}, {16, HID_KEYBOARD_MAX_KEYS, 0, false}}};
}

#endif
