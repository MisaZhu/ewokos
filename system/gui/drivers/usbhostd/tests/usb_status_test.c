#include <assert.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <usb/usb_defs.h>
#define USB_MAX_DEVS 8
#define USB_MAX_INPUTS 8
typedef struct {
    bool present, is_hub;
    int root_port, parent, parent_port;
    uint16_t vid, pid;
    const char* rvn_mode;
    unsigned hid_count;
    hid_candidate_t hid[USB_MAX_CANDIDATES];
} usb_dev_t;
typedef struct {
    bool present;
    int dev_idx, type, iface_num, ep_addr;
    struct { int fields, id; } keyboard;
    struct { bool valid; } touchpad;
} usb_input_dev_t;
static usb_dev_t _devs[USB_MAX_DEVS];
static usb_input_dev_t _inputs[USB_MAX_INPUTS];
static const char* hid_input_type_name(int t) { return t ? "composite" : "mouse"; }
#include "../usb_status.h"

static void check_presence(int attached) {
    char* reply = usb_status(false);
    assert(reply && !strcmp(reply, attached ? "keyboard=1\n" : "keyboard=0\n"));
    free(reply);
}
int main(void) {
    check_presence(0);
    _devs[0] = (usb_dev_t){.present = true, .vid = 0x12d1, .pid = 0x10b8,
        .hid_count = 1, .hid = {{.iface_num = 2, .ep_addr = 0x81,
        .report_desc_len = 679, .max_packet = 64}}};
    check_presence(0);
    char* reply = usb_status(true);
    assert(strstr(reply, "12d1:10b8") && strstr(reply, "iface=2") &&
        strstr(reply, "ep=81 mps=64 desc=679 type=unclaimed kbd=0"));
    free(reply);
    _inputs[0] = (usb_input_dev_t){.present = true, .iface_num = 2, .ep_addr = 0x81};
    check_presence(0);
    _devs[0].rvn_mode = "report";
    _inputs[0].type = 1;
    _inputs[0].keyboard.fields = 2;
    _inputs[0].keyboard.id = 7;
    _inputs[0].touchpad.valid = true;
    check_presence(1);
    reply = usb_status(true);
    assert(strstr(reply, "type=composite kbd=1 rid=7 pad=1 rvn=report"));
    free(reply);
    _devs[0].present = false;
    check_presence(0);
    puts("USB read-only device and keyboard status passed");
}
