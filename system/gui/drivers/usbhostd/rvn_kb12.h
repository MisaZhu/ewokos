#ifndef USBHOSTD_RVN_KB12_H
#define USBHOSTD_RVN_KB12_H

/* Gaokun3 RVN-KB12 has a second mouse on MI_00 and vendor bulk on MI_01.
 * MI_02 multiplexes keyboard, pointer, pad and vendor collections. The
 * configuration descriptor gives no report IDs. Never infer one from
 * the collection number, and never interpret an unknown report as keys. */
static bool rvn_receiver(const usb_dev_t* d) {
    return d->vid == 0x12d1 && d->pid == 0x10b8;
}

static bool rvn_mouse(const usb_dev_t* d, const hid_candidate_t* c) {
    return rvn_receiver(d) && c->valid &&
            c->iface_num == 0 && c->subclass == USB_SUBCLASS_BOOT &&
            c->protocol == USB_PROTOCOL_MOUSE && c->ep_addr == 0x83 &&
            c->max_packet == 64;
}

/* Never pass a rejected report (including vendor IDs) through as raw
 * motion. Only use a boot frame after successful SET_PROTOCOL(Boot). */
static int rvn_register_mouse(int idx, const hid_candidate_t* c, const uint8_t* desc) {
    usb_dev_t* d = &_devs[idx];
    mouse_parser_t mouse;
    bool report = desc && hid_probe_mouse_report(desc, c->report_desc_len, &mouse) &&
            mouse_parser_sane(&mouse, c->max_packet, true) &&
            usb_hid_set_protocol(d->hdev, c->iface_num, 1) >= 0;
    if (!report && usb_hid_set_protocol(d->hdev, c->iface_num, 0) < 0)
        return -1;
    (void)usb_hid_set_idle(d->hdev, c->iface_num);
    int slot = usb_input_setup(idx, c, HID_INPUT_MOUSE);
    if (slot < 0) return -1;
    if (report) _inputs[slot].mouse = mouse;
    _inputs[slot].rvn_boot = !report;
    _inputs[slot].report_len = c->max_packet;
    return 0;
}

static bool rvn_keyboard(const usb_dev_t* d, const hid_candidate_t* c) {
    return rvn_receiver(d) && c->valid &&
            c->iface_num == 2 && c->subclass == USB_SUBCLASS_BOOT &&
            c->protocol == USB_PROTOCOL_KEYBOARD && c->ep_addr == 0x81 &&
            c->max_packet == 64;
}

static bool rvn_boot_frame(const uint8_t* data, int len) {
    return len == HID_KEYBOARD_REPORT_SIZE && data[1] == 0;
}

static int rvn_register(int idx, const hid_candidate_t* c, const uint8_t* desc) {
    usb_dev_t* d = &_devs[idx];
    mouse_parser_t mouse;
    touchpad_parser_t pad;
    int len = c->report_desc_len;

    /* The cover ACKs SET_PROTOCOL(Report) but keeps sending the standard
     * eight-byte boot frame for its keyboard. Do not switch the interface to
     * Boot: the touchpad stops reporting then. Parse only the keyboard with
     * the boot layout and leave the interface in Report protocol so the
     * MI_02 pointer/touchpad parsers keep receiving their report-ID frames. */
    bool pointer = desc && hid_probe_mouse_report(desc, len, &mouse) &&
            mouse.has_report_id && mouse_parser_sane(&mouse, c->max_packet, false);
    bool touchpad = desc && hid_probe_touchpad_report(desc, len, &pad) &&
            pad.has_report_id;
    if (pointer && touchpad && mouse.report_id == pad.report_id)
        pointer = false;
    if (usb_hid_set_protocol(d->hdev, c->iface_num, 1) < 0)
        slog("usbhostd: rvn SET_PROTOCOL(Report) failed; using boot frames\n");
    (void)usb_hid_set_idle(d->hdev, c->iface_num);
    int slot = usb_input_setup(idx, c, pointer ? HID_INPUT_COMPOSITE :
            touchpad ? HID_INPUT_TOUCHPAD : HID_INPUT_KEYBOARD);
    if (slot < 0) {
        d->rvn_mode = "open-failed";
        return -1;
    }
    usb_input_dev_t* in = &_inputs[slot];
    /* Some revisions also emit the keyboard report advertised in the
     * descriptor. Only accept a tagged layout distinct from other inputs. */
    keyboard_layout_t tagged;
    if (desc && keyboard_parse(desc, len, &tagged) && tagged.id &&
            tagged.bytes < c->max_packet &&
            (!pointer || tagged.id != mouse.report_id) &&
            (!touchpad || tagged.id != pad.report_id))
        in->keyboard = tagged;
    else
        in->keyboard = keyboard_boot_layout(0);
    in->rvn_boot = true;
    in->report_len = c->max_packet;
    if (pointer) {
        in->mouse = mouse;
        in->mouse_report_id = mouse.report_id;
    }
    if (touchpad) {
        in->touchpad = pad;
        in->tp_last_activity_ms = kernel_tic_ms(0);
        /* What hid-multitouch does after its reset+rebind: Input Mode
         * (report 10) = Touchpad and the Surface/Button switches (report 11)
         * = 1. Without these the cover only sends keyboard boot frames. */
        static const uint8_t input_mode = 3;
        static const uint8_t switches = 3;
        int mode_ret = usb_hid_set_report(d->hdev, c->iface_num,
                USB_HID_REPORT_FEATURE, 10, &input_mode, 1);
        int switch_ret = usb_hid_set_report(d->hdev, c->iface_num,
                USB_HID_REPORT_FEATURE, 11, &switches, 1);
        slog("usbhostd: rvn touchpad mode=%d switches=%d\n",
                mode_ret, switch_ret);
    }
    d->rvn_mode = "boot-frames";
    slog("usbhostd: rvn keyboard boot-frames ptr=%d/%u pad=%d/%u\n",
            pointer, pointer ? mouse.report_id : 0,
            touchpad, touchpad ? pad.report_id : 0);
    return 0;
}
#endif
