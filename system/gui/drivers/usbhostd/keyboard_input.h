#ifndef USBHOSTD_KEYBOARD_INPUT_H
#define USBHOSTD_KEYBOARD_INPUT_H

/* A single endpoint may also carry PTP and/or mouse reports.
 * 0 forwards to other parsers, -1 consumes invalid/duplicate key reports,
 * 1 accepts a new snapshot. Only dispatch may set the queue wakeup edge. */
static int keyboard_input(usb_input_dev_t* in, const uint8_t* report,
        int len, bool* any_edge) {
    if (len <= 0) return -1;
    const keyboard_layout_t* layout = &in->keyboard;
    if (!layout->fields) return 0;
    keyboard_layout_t boot;
    if (in->rvn_boot) {
        /* MI_02 shares one endpoint. Accept an exact tagged keyboard
         * packet or an untagged eight-byte boot frame. Other lengths
         * must reach the pointer/touchpad decoders unchanged. */
        if ((in->touchpad.valid && report[0] == in->touchpad.report_id &&
                len == in->touchpad.report_bytes) ||
                (in->mouse.valid && report[0] == in->mouse.report_id &&
                len == in->mouse.report_bytes))
            return 0;
        bool tagged = layout->id && report[0] == layout->id && len == layout->bytes + 1;
        if (!tagged) {
            if (!rvn_boot_frame(report, len))
                return in->type == HID_INPUT_KEYBOARD ? -1 : 0;
            boot = keyboard_boot_layout(0);
            layout = &boot;
        }
    } else if (layout->id && report[0] != layout->id) {
        return 0;
    }
    uint8_t payload[HID_KEYBOARD_EVENT_SIZE];
    if (!keyboard_normalize(layout, report, len, payload)) return -1;
    if (in->keys_valid && !memcmp(in->last_keys, payload, sizeof(payload)))
        return -1;
    memcpy(in->last_keys, payload, sizeof(payload));
    in->keys_valid = true;
    if (keyboard_dispatch(in->dev_idx, payload)) *any_edge = true;
    return 1;
}

#endif
