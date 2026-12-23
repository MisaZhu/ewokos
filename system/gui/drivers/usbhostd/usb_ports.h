#ifndef USBHOSTD_PORTS_H
#define USBHOSTD_PORTS_H

/* usb_lock serializes scans and commands. The changes register is consumed
 * only by scans, never by devcmd. The bitmaps use the BSP's 1-based ports. */
static struct {
    unsigned scans, failures;
    int count;
    uint32_t connected, changes;
    int root, parent, port;
    uint16_t vid, pid;
    const char* stage;
} port_diag;

static uint32_t usb_port_bit(int p) {
    return p >= 1 && p <= 32 ? 1u << (p - 1) : 0;
}

/* Consult the optional BSP schedule only for unclaimed, connected roots.
 * A deferred scan is neither a disconnect nor an enumeration failure. */
static bool usb_root_should_probe(int port, bool connected, bool claimed,
        bool (*deferred)(int)) {
    return connected && !claimed && (!deferred || !deferred(port));
}

/* Root zero means the entire host. Include disks behind hubs. */
static bool usb_has_disk(int root) {
    for (int i = 0; i < USB_MAX_DEVS; i++) {
        const usb_dev_t* d = &_devs[i];
        if (d->present && (!root || d->root_port == root) &&
                bsp_usb_msc_attached(d->hdev)) return true;
    }
    return false;
}

static bool usb_retry_keyboard(int parent, int claimed, bool keyboard, int root) {
    return parent < 0 && !claimed && keyboard && !usb_has_disk(root);
}

/* A change bit is only a hint: the BSP may have acknowledged it before a
 * low CCS sample arrives. Require consecutive low samples on a live disk
 * or its hub. A port change with CCS still high is not a reason to reset it. */
static bool usb_root_gone(uint8_t* misses, bool connected, bool changed, bool disk) {
    if (connected) {
        *misses = 0;
        return false;
    }
    if (*misses < 3) ++*misses;
    return disk ? *misses >= 3 : changed || *misses >= 2;
}

static void usb_note_failure(const char* stage, int root, int parent, int port,
        uint16_t vid, uint16_t pid) {
    port_diag.failures++;
    port_diag.stage = stage;
    port_diag.root = root;
    port_diag.parent = parent;
    port_diag.port = port;
    port_diag.vid = vid;
    port_diag.pid = pid;
}

/* Reserve all 4096 bytes for the optional hardware-specific, read-only
 * snapshot. Older BSPs still expose every sampled flat port up to bit 32. */
static char* usb_ports(int (*status)(char*, int)) {
    enum { HEADER = 320, BSP_SIZE = 4096 };
    char* out = malloc(HEADER + BSP_SIZE + 1);
    if (!out) return NULL;
    int n = snprintf(out, HEADER,
            "scans=%u roots=%d connected=%08x changes=%08x\n"
            "failures=%u last=%s root=%d parent=%d port=%d vid:pid=%04x:%04x\n",
            port_diag.scans, port_diag.count, port_diag.connected, port_diag.changes,
            port_diag.failures, port_diag.stage ? port_diag.stage : "none",
            port_diag.root, port_diag.parent, port_diag.port, port_diag.vid, port_diag.pid);
    if (n < 0 || n >= HEADER) {
        free(out);
        return NULL;
    }
    int written = status ? status(out + n, BSP_SIZE) : 0;
    if (written > 0 && written <= BSP_SIZE) {
        out[n + written] = 0;
        return out;
    }
    out[n] = 0;
    for (int p = 1; p <= port_diag.count && p <= 32; p++) {
        int len = snprintf(out + n, HEADER + BSP_SIZE - n, "root=%d connected=%d\n",
                p, !!(port_diag.connected & usb_port_bit(p)));
        if (len <= 0 || len >= HEADER + BSP_SIZE - n) break;
        n += len;
    }
    return out;
}

#endif
