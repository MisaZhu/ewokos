#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define USB_MAX_DEVS 8
typedef struct { bool present; int root_port, hdev; } usb_dev_t;
static usb_dev_t _devs[USB_MAX_DEVS];
static bool bsp_usb_msc_attached(int hdev) { return hdev == 42; }
#include "../usb_ports.h"

static int full(char* p, int n) {
    assert(n == 4096);
    memset(p, 'A', n);
    return n;
}
static int broken(char* p, int n) {
    memset(p, 'Z', n);
    return n + 1;
}

static unsigned calls;
static bool defer_mp(int port) {
    ++calls;
    return port == 3;
}

int main(void) {
    assert(usb_root_should_probe(3, true, false, NULL));
    assert(!usb_root_should_probe(3, false, false, defer_mp));
    assert(!usb_root_should_probe(3, true, true, defer_mp));
    assert(!calls);
    assert(!usb_root_should_probe(3, true, false, defer_mp));
    assert(usb_root_should_probe(7, true, false, defer_mp));
    assert(calls == 2 && !port_diag.failures);
    /* The receiver at root 7 must not mask a keyboard on another port. */
    _devs[0] = (usb_dev_t){true, 7, 1};
    _devs[1] = (usb_dev_t){true, 7, 42};
    assert(usb_has_disk(0) && usb_has_disk(7) && !usb_has_disk(2));
    assert(!usb_retry_keyboard(-1, 0, true, 7));
    assert(usb_retry_keyboard(-1, 0, true, 2));
    assert(!usb_retry_keyboard(-1, 1, true, 2));
    assert(!usb_retry_keyboard(0, 0, true, 2));
    assert(!usb_retry_keyboard(-1, 0, false, 2));
    uint8_t misses = 0;
    assert(!usb_root_gone(&misses, false, true, true));
    assert(!usb_root_gone(&misses, true, true, true) && misses == 0);
    assert(!usb_root_gone(&misses, false, false, true));
    assert(!usb_root_gone(&misses, false, false, true));
    assert(usb_root_gone(&misses, false, false, true));
    misses = 0;
    assert(!usb_root_gone(&misses, false, false, false));
    assert(usb_root_gone(&misses, false, false, false));
    assert(usb_port_bit(32) == 0x80000000u && !usb_port_bit(0) && !usb_port_bit(33));

    port_diag.count = 8;
    port_diag.connected = usb_port_bit(7);
    char* s = usb_ports(NULL);
    assert(strstr(s, "last=none") && strstr(s, "root=7 connected=1\n") &&
           strstr(s, "root=2 connected=0\n"));
    free(s);
    usb_note_failure("reset", 2, -1, 0, 0, 0);
    usb_note_failure("hid_open", 3, -1, 0, 0x12d1, 0x10b8);
    s = usb_ports(full);
    assert(strstr(s, "failures=2 last=hid_open root=3") && strstr(s, "vid:pid=12d1:10b8"));
    assert(strlen(strchr(s, 'A')) == 4096);
    free(s);
    s = usb_ports(broken);
    assert(strstr(s, "root=7 connected=1\n") && !strchr(s, 'Z'));
    free(s);
    puts("USB root port diagnostics, retry and disk protection passed");
}
