#ifndef USBHOSTD_STATUS_H
#define USBHOSTD_STATUS_H

/* Caller holds usb_lock. Inspect only the cached enumeration, never issue a
 * bus transfer from a status request. No serial numbers or key data. */
static char* usb_status(bool devices) {
    unsigned attached = 0;
    for (int i = 0; i < USB_MAX_INPUTS; i++) {
        const usb_input_dev_t* in = &_inputs[i];
        if (in->present && in->keyboard.fields && in->dev_idx >= 0 &&
                in->dev_idx < USB_MAX_DEVS && _devs[in->dev_idx].present) {
            attached = 1;
            break;
        }
    }

    size_t cap = 24;
    if (devices)
        cap += USB_MAX_DEVS * (96 + USB_MAX_CANDIDATES * 160);
    char* out = malloc(cap);
    if (!out) return NULL;
    int pos = snprintf(out, cap, "keyboard=%u\n", attached);
    if (!devices) return out;
    for (int i = 0; i < USB_MAX_DEVS; i++) {
        const usb_dev_t* d = &_devs[i];
        if (!d->present) continue;
        if (pos < 0 || (size_t)pos >= cap) break;
        int n = snprintf(out + pos, cap - pos,
                "dev=%d vid:pid=%04x:%04x root=%d parent=%d port=%u hub=%d hid=%u\n",
                i, d->vid, d->pid, d->root_port, d->parent, d->parent_port,
                d->is_hub, d->hid_count);
        if (n < 0) break;
        pos += n;
        for (unsigned j = 0; j < d->hid_count; j++) {
            const hid_candidate_t* c = &d->hid[j];
            const usb_input_dev_t* in = NULL;
            for (int k = 0; k < USB_MAX_INPUTS; k++) {
                if (_inputs[k].present && _inputs[k].dev_idx == i &&
                        _inputs[k].iface_num == c->iface_num && _inputs[k].ep_addr == c->ep_addr) {
                    in = &_inputs[k];
                    break;
                }
            }
            if ((size_t)pos >= cap) break;
            n = snprintf(out + pos, cap - pos,
                    " iface=%u sub=%u proto=%u ep=%02x mps=%u desc=%u type=%s kbd=%u rid=%u pad=%u%s%s\n",
                    c->iface_num, c->subclass, c->protocol, c->ep_addr,
                    c->max_packet, c->report_desc_len,
                    in ? hid_input_type_name(in->type) : "unclaimed",
                    in && in->keyboard.fields ? 1u : 0u,
                    in ? in->keyboard.id : 0u, in && in->touchpad.valid ? 1u : 0u,
                    c->iface_num == 2 && d->rvn_mode ? " rvn=" : "",
                    c->iface_num == 2 && d->rvn_mode ? d->rvn_mode : "");
            if (n < 0) break;
            pos += n;
        }
    }
    return out;
}
#endif
