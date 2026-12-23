#ifndef USBHOSTD_KEYBOARD_INPUT_H
#define USBHOSTD_KEYBOARD_INPUT_H

/* A single endpoint may also carry PTP and/or mouse reports.
 * 0 forwards to other parsers, -1 consumes invalid/duplicate key reports,
 * 1 accepts a new snapshot. Only dispatch may set the queue wakeup edge. */
static int keyboard_input(usb_input_dev_t* in, const uint8_t* report,
        int len, bool* any_edge) {
    if (len <= 0) return -1;
    if (!in->keyboard.fields || (in->keyboard.id && report[0] != in->keyboard.id))
        return 0;
    uint8_t payload[HID_KEYBOARD_EVENT_SIZE];
    if (in->rvn_boot && !rvn_boot_frame(report, len)) {
        /* The cover sends standard eight-byte boot frames for its keyboard
         * and report-ID frames for its touchpad on the same endpoint. The
         * keyboard uses the boot layout; leave everything else to the
         * pointer/touchpad parsers. */
        if (in->type == HID_INPUT_COMPOSITE || in->type == HID_INPUT_TOUCHPAD)
            return 0;
        return -1;
    }
    if (!keyboard_normalize(&in->keyboard, report, len, payload)) return -1;
    if (in->keys_valid && !memcmp(in->last_keys, payload, sizeof(payload)))
        return -1;
    memcpy(in->last_keys, payload, sizeof(payload));
    in->keys_valid = true;
    if (keyboard_dispatch(in->dev_idx, payload)) *any_edge = true;
    return 1;
}

#endif
