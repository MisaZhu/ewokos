#ifndef USBHOSTD_KEYBOARD_SNAPSHOT_H
#define USBHOSTD_KEYBOARD_SNAPSHOT_H

/* hid_keybd sees a single stream of snapshots. A detached keyboard cannot
 * send its final key-up, but removing an unrelated dock or keyboard must
 * not release the current keyboard's keys. Serialized by usb_lock. */
static int keyboard_owner = -1;

static bool keyboard_dispatch(int dev_idx, const uint8_t* report) {
    static const uint8_t empty[HID_KEYBOARD_EVENT_SIZE] = {0};
    bool released = !memcmp(report, empty, sizeof(empty));
    /* An idle dock keyboard's first report must not cancel a held cover key. */
    if (released && keyboard_owner >= 0 && keyboard_owner != dev_idx)
        return false;
    keyboard_owner = released ? -1 : dev_idx;
    return hid_dispatch_evt(HID_REPORT_ID_KEYBOARD, report, HID_KEYBOARD_EVENT_SIZE);
}

static void keyboard_detach(int dev_idx) {
    if (keyboard_owner == dev_idx) {
        const uint8_t released[HID_KEYBOARD_EVENT_SIZE] = {0};
        keyboard_dispatch(dev_idx, released);
    }
}

#endif
