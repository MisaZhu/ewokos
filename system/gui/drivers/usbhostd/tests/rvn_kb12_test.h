#include "../usb_candidates.h"

/* Transport mock; parse the actual Windows configuration and use the
 * synthetic HID collections from keyboard_report_test for report IDs. */
typedef struct {
    uint16_t vid, pid;
    int root_port, parent, parent_port, hdev;
    const char* rvn_mode;
} usb_dev_t;
typedef struct {
    keyboard_layout_t keyboard;
    mouse_parser_t mouse;
    touchpad_parser_t touchpad;
    unsigned tp_last_activity_ms, mouse_report_id, report_len;
    bool rvn_boot, keys_valid;
    int dev_idx, type;
    uint8_t last_keys[HID_KEYBOARD_EVENT_SIZE];
} usb_input_dev_t;
enum { HID_INPUT_MOUSE, HID_INPUT_COMPOSITE, HID_INPUT_TOUCHPAD, HID_INPUT_KEYBOARD };
static usb_input_dev_t _inputs[1];
static usb_dev_t _devs[1];
static int protocol, calls, fail_protocol, fail_open, opens, input_type;

static int usb_hid_set_protocol(int dev, int iface, int mode) {
    assert(dev == 8 && (iface == 2 || iface == 0));
    protocol = mode;
    calls++;
    return mode == fail_protocol ? -1 : 0;
}
static int usb_hid_set_idle(int dev, int iface) {
    assert(dev == 8 && (iface == 2 || iface == 0));
    return 0;
}
static unsigned kernel_tic_ms(int unused) { return !unused; }
static int usb_input_setup(int idx, const hid_candidate_t* c, int type) {
    assert(!idx && (c->ep_addr == 0x81 || c->ep_addr == 0x83));
    opens++;
    input_type = type;
    memset(_inputs, 0, sizeof _inputs);
    _inputs[0].type = type;
    return fail_open ? -1 : 0;
}
static void slog(const char* fmt, ...) { (void)fmt; }
#include "../rvn_kb12.h"

static int events;
static uint8_t last[HID_KEYBOARD_EVENT_SIZE];
static bool hid_dispatch_evt(uint8_t id, const uint8_t* report, uint8_t len) {
    assert(id == HID_REPORT_ID_KEYBOARD && len == sizeof(last));
    memcpy(last, report, len);
    events++;
    return true;
}
#include "../keyboard_snapshot.h"
#include "../keyboard_input.h"

static void test_typing(usb_input_dev_t* in) {
    const uint8_t abc123[] = {4, 5, 6, 30, 31, 32};
    const uint8_t idle[8] = {0};
    events = 0;
    for (unsigned i = 0; i < sizeof(abc123); ++i) {
        bool edge = false;
        uint8_t key[8] = {0};
        uint8_t expected[8] = {0, 0, abc123[i]};
        key[2] = abc123[i];
        if (!in->rvn_boot) key[0] = 7;
        assert(keyboard_input(in, key, 8, &edge) == 1 && edge);
        assert(!memcmp(last, expected, sizeof(last)));
        edge = false;
        assert(keyboard_input(in, key, 8, &edge) == -1);
        int short_frame = (in->rvn_boot && (in->type == HID_INPUT_COMPOSITE ||
                in->type == HID_INPUT_TOUCHPAD)) ? 0 : -1;
        assert(keyboard_input(in, key, 7, &edge) == short_frame);
        if (!in->rvn_boot) {
            uint8_t other[8] = {3, 0, 4}; /* pad, mouse, media, vendor */
            const uint8_t ids[] = {3, 1, 4, 0xf0};
            for (unsigned j = 0; j < sizeof(ids); ++j) {
                other[0] = ids[j];
                assert(keyboard_input(in, other, 8, &edge) == 0);
            }
        }
        assert(!edge && !memcmp(last, expected, sizeof(last)));
        key[2] = 0;
        assert(keyboard_input(in, key, 8, &edge) == 1 && edge);
        assert(!memcmp(last, idle, sizeof(last)));
    }
    keyboard_detach(in->dev_idx);
    assert(events == 12);
}

static void test_rvn(void) {
    static const uint8_t config[] = {
        0x09,0x02,0x60,0x00,0x03,0x01,0x00,0xe0,0x32,0x09,0x04,0x00,
        0x00,0x02,0x03,0x01,0x02,0x00,0x09,0x21,0x11,0x01,0x00,0x01,
        0x22,0x93,0x00,0x07,0x05,0x83,0x03,0x40,0x00,0x01,0x07,0x05,
        0x06,0x03,0x40,0x00,0x01,0x09,0x04,0x01,0x00,0x02,0xff,0x00,
        0x00,0x00,0x07,0x05,0x85,0x02,0x40,0x00,0x00,0x07,0x05,0x02,
        0x02,0x40,0x00,0x00,0x09,0x04,0x02,0x00,0x02,0x03,0x01,0x01,
        0x00,0x09,0x21,0x11,0x01,0x00,0x01,0x22,0xa7,0x02,0x07,0x05,
        0x81,0x03,0x40,0x00,0x01,0x07,0x05,0x04,0x03,0x40,0x00,0x01,
    };
    hid_candidate_t candidates[USB_MAX_CANDIDATES] = {0};
    assert(sizeof config == 96);
    assert(usb_parse_candidates(config, sizeof config, candidates, USB_MAX_CANDIDATES) == 2);
    usb_dev_t* d = &_devs[0];
    *d = (usb_dev_t){.vid=0x12d1, .pid=0x10b8, .root_port=3, .parent=-1, .hdev=8};
    hid_candidate_t c = candidates[1];
    assert(!rvn_keyboard(d, candidates) && candidates[0].ep_addr == 0x83);
    assert(rvn_keyboard(d, &c) && c.report_desc_len == 679 && c.interval == 1);
    usb_dev_t other = {.vid=0x1ea7, .pid=2};
    assert(!rvn_keyboard(&other, &c));
    c.iface_num = 1;
    assert(!rvn_keyboard(d, &c));
    c = candidates[1];

    fail_protocol = 0; /* mode 0 fails, mode 1 succeeds */
    calls = 0;
    assert(!rvn_register(0, &c, NULL) && protocol == 1 && calls == 1);
    assert(input_type == HID_INPUT_KEYBOARD && _inputs[0].rvn_boot);
    assert(!strcmp(d->rvn_mode, "boot-frames"));
    test_typing(&_inputs[0]);
    uint8_t frame[9] = {2,0,4}, result[8];
    assert(rvn_boot_frame(frame,8) && !rvn_boot_frame(frame,7) && !rvn_boot_frame(frame,9));
    assert(keyboard_normalize(&_inputs[0].keyboard, frame, 8, result));
    assert(!memcmp(frame,result,8));
    frame[1] = 1;
    assert(!rvn_boot_frame(frame,8));

    const uint8_t desc[] = {KEYS, MEDIA, MOUSE, PAD};
    c.report_desc_len = sizeof desc;
    calls = 0;
    assert(!rvn_register(0, &c, desc) && protocol == 1 && calls == 1);
    assert(input_type == HID_INPUT_COMPOSITE && _inputs[0].rvn_boot);
    assert(!strcmp(d->rvn_mode, "boot-frames"));
    assert(_inputs[0].mouse_report_id == 1 && _inputs[0].touchpad.report_id == 3);
    assert(_inputs[0].keyboard.id == 0 && _inputs[0].keyboard.bytes == 8);
    assert(_inputs[0].report_len == 64);
    /* A non-boot frame must fall through to the touchpad parser. */
    uint8_t pad_frame[10] = {3,0,1,2,3,4,5,6,7,8};
    bool edge = false;
    assert(keyboard_input(&_inputs[0], pad_frame, sizeof pad_frame, &edge) == 0);
    /* MI_02 sends boot frames even with Report protocol selected. A
     * modifier mask may equal a descriptor ID. Keep the modifiers and
     * never reinterpret the reserved byte as a tagged modifier field. */
    usb_input_dev_t shared = _inputs[0];
    shared.touchpad.report_bytes = 8;
    uint8_t chord[8] = {7,0,4};
    assert(keyboard_input(&shared, chord, sizeof chord, &edge) == 1 && edge);
    assert(!memcmp(last, chord, sizeof chord));
    edge = false;
    uint8_t tagged[8] = {7,2,4};
    assert(!keyboard_input(&shared, tagged, sizeof tagged, &edge) && !edge);
    uint8_t pad30[30] = {7,0,4};
    assert(!keyboard_input(&shared, pad30, sizeof pad30, &edge) && !edge);
    assert(!memcmp(last, chord, sizeof chord));
    chord[0] = shared.touchpad.report_id;
    assert(keyboard_input(&shared, chord, sizeof chord, &edge) == 1 && edge);
    assert(!memcmp(last, chord, sizeof chord));
    keyboard_detach(shared.dev_idx);
    assert(!memcmp(last, (uint8_t[8]){0}, sizeof last));
    fail_protocol = 1; /* Report protocol failure is non-fatal now */
    calls = 0;
    assert(!rvn_register(0, &c, desc) && calls == 1 && protocol == 1);
    assert(_inputs[0].rvn_boot && _inputs[0].touchpad.valid);
    c.report_desc_len--;
    calls = 0;
    fail_protocol = 0;
    assert(!rvn_register(0, &c, desc) && calls == 1 && protocol == 1);
    fail_open = 1;
    assert(rvn_register(0, &c, NULL) < 0 && !strcmp(d->rvn_mode,"open-failed"));
    fail_protocol = -1;
    fail_open = 0;
    /* Exercise the observed length without guessing the actual IDs. */
    uint8_t full[679];
    memcpy(full, desc, sizeof desc);
    memset(full + sizeof desc, 0x14, sizeof full - sizeof desc); /* Logical Minimum 0 */
    c = candidates[1];
    assert(!rvn_register(0, &c, full) && protocol == 1 && input_type == HID_INPUT_COMPOSITE);
    assert(_inputs[0].rvn_boot && _inputs[0].touchpad.valid);
    test_typing(&_inputs[0]);
    assert(!rvn_mouse(d, &c));
    c = candidates[0];
    assert(rvn_mouse(d, &c) && !rvn_mouse(&other, &c) && c.report_desc_len == 147);
    const uint8_t pointer[] = {MEDIA, MOUSE};
    c.report_desc_len = sizeof pointer;
    assert(!rvn_register_mouse(0, &c, pointer) && protocol == 1 && input_type == HID_INPUT_MOUSE);
    uint8_t motion[] = {1,0,1,1};
    assert(mouse_normalize_report(&_inputs[0].mouse, motion, 4, result) > 0);
    assert(mouse_normalize_report(&_inputs[0].mouse, motion, 3, result) < 0);
    motion[0] = 4;
    assert(mouse_normalize_report(&_inputs[0].mouse, motion, 4, result) < 0);
    assert(!rvn_register_mouse(0, &c, NULL) && protocol == 0 && _inputs[0].rvn_boot);
    fail_protocol = 0;
    assert(rvn_register_mouse(0, &c, NULL) < 0);
    puts("RVN-KB12 USB configuration, composite, boot, protocol and endpoint failures passed");
}
