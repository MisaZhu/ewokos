#ifndef USBHOSTD_CANDIDATES_H
#define USBHOSTD_CANDIDATES_H

#include <usb/usb_defs.h>

static int usb_parse_candidates(const uint8_t* cfg, int cfg_len,
        hid_candidate_t* candidates, int max_candidates) {
    const usb_iface_desc_t* current_iface = NULL;
    uint16_t current_report_desc_len = 0;
    int count = 0;

    for (int off = 0; off + 2 <= cfg_len; ) {
        uint8_t len = cfg[off];
        uint8_t type = cfg[off + 1];

        if (len < 2 || off + len > cfg_len) {
            break;
        }

        if (type == USB_DESC_INTERFACE && len >= sizeof(usb_iface_desc_t)) {
            current_iface = (const usb_iface_desc_t*)(cfg + off);
            current_report_desc_len = 0;
        }
        else if (type == USB_DESC_HID && current_iface != NULL && len >= sizeof(usb_hid_desc_t)) {
            const usb_hid_desc_t* hid = (const usb_hid_desc_t*)(cfg + off);
            current_report_desc_len = hid->wReportDescriptorLength;
        }
        else if (type == USB_DESC_ENDPOINT &&
                current_iface != NULL &&
                len >= sizeof(usb_ep_desc_t) &&
                current_iface->bInterfaceClass == USB_CLASS_HID) {
            const usb_ep_desc_t* ep = (const usb_ep_desc_t*)(cfg + off);

            if ((ep->bEndpointAddress & USB_ENDPOINT_IN) != 0 &&
                    (ep->bmAttributes & 0x3u) == USB_ENDPOINT_XFER_INTERRUPT &&
                    count < max_candidates) {
                candidates[count].valid = true;
                candidates[count].iface_num = current_iface->bInterfaceNumber;
                candidates[count].subclass = current_iface->bInterfaceSubClass;
                candidates[count].protocol = current_iface->bInterfaceProtocol;
                candidates[count].ep_addr = ep->bEndpointAddress;
                /* bInterval is passed through verbatim: the bsp layer
                   decides how to honour it on its controller */
                candidates[count].interval = ep->bInterval == 0 ? 10 : ep->bInterval;
                candidates[count].max_packet = (uint16_t)(ep->wMaxPacketSize & 0x07FFu);
                candidates[count].report_desc_len = current_report_desc_len;
                count++;
            }
        }

        off += len;
    }
    return count;
}

#endif
