/*
 * usbhostd: USB HID host daemon on /dev/usb0.
 *
 * Platform-neutral policy layer: device enumeration, HID report-descriptor
 * classification (libhid's hid_report), report-ID based fan-out to
 * hid_keybd/hid_moused/hid_touchd (libhid's hid_srv), and the vdevice
 * glue. All controller access goes through the machine's bsp_usb layer,
 * which rides on the concrete HCD in libs/arch_<HW> (xHCI on raspi5,
 * DWC2 on raspix, ...).
 *
 * Policy notes that hold on every platform:
 *  - hubs work through the standard hub class requests;
 *  - interrupt-IN endpoints are opened once and polled from the loop;
 *  - a STALL needs the device-side halt cleared or the endpoint stays
 *    dead until replug.
 */
#include <stdlib.h>
#include <stdint.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/vfs.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/usbhci.h>
#include <ewoksys/usb_uvc.h>
#include <ewoksys/usbnet.h>
#include <ewoksys/mtp.h>
#include <usb/bsp_usb.h>
#include <usb/usb_defs.h>
#include <hid/hid_defs.h>
#include <hid/hid_report.h>
#include <hid/hid_joystick.h>
#include <hid/hid_srv.h>
#include <pthread.h>

/* Older BSPs do not implement the QCOM8GEN3 MSC auto-mount policy hook. */
extern void bsp_usb_set_msc_auto_mount(bool enabled) __attribute__((weak));
extern void bsp_usb_set_yield_hook(void (*fn)(void)) __attribute__((weak));
extern void bsp_usb_set_wait_hook(void (*fn)(void)) __attribute__((weak));

/* UVC webcam claim hooks: only BSPs with isochronous support (orin.nano)
 * provide them; every other platform links them as NULL and the guarded
 * calls below degrade to "no camera". */
extern int  bsp_usb_uvc_probe(bsp_usb_dev_t* dev, const uint8_t* cfg,
        int cfg_len) __attribute__((weak));
extern void bsp_usb_uvc_detach(bsp_usb_dev_t* dev) __attribute__((weak));
extern bool bsp_usb_uvc_attached(bsp_usb_dev_t* dev) __attribute__((weak));
extern int  bsp_usb_uvc_cntl(vdevice_t* vdev, int from_pid, int cmd,
        proto_t* in, proto_t* out) __attribute__((weak));
extern void bsp_usb_uvc_poll(void) __attribute__((weak));
extern void bsp_usb_prescan(void) __attribute__((weak));
extern bool bsp_usb_uvc_streaming(void) __attribute__((weak));

/* CDC Ethernet (ECM) claim hooks: only BSPs with bulk support provide
 * them (raspix dwc2 serves the QEMU usb-net device); every other
 * platform links them as NULL and the guarded calls degrade to "no usb
 * network". Frames are served to a board net driver over dev_cntl
 * (USBNET_CMD_*). */
extern int  bsp_usb_net_probe(bsp_usb_dev_t* dev, const uint8_t* cfg,
        int cfg_len) __attribute__((weak));
extern void bsp_usb_net_detach(bsp_usb_dev_t* dev) __attribute__((weak));
extern int  bsp_usb_net_cntl(vdevice_t* vdev, int from_pid, int cmd,
        proto_t* in, proto_t* out) __attribute__((weak));

/* ---- multi-task serialization ----
 * usbhostd runs multi-task: MSC/BT dev_cntl does synchronous xHCI I/O on
 * kernel IPC workers, HID reads run on workers, and usb_step polls from its
 * own loop thread. Previously single-task, dev_cntl ran in the ipc_disable
 * interrupt context, so a burst of MSC commands starved sdfsd rootfs I/O on
 * the shared USB disk and wedged the whole fork chain. Serialize all daemon
 * state (_devs/_inputs, hid_srv subscriber queues) and hardware access under
 * one recursive lock; the IPC main context only dispatches and never blocks
 * on a transfer. EwokOS pthread mutexes are non-recursive (attributes are
 * ignored), so build recursion on owner-tid + depth guarded by mutex+cond. */
static pthread_mutex_t _usb_m = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  _usb_c = PTHREAD_COND_INITIALIZER;
static pid_t _usb_owner = 0;
static int _usb_depth = 0;
/* usb_msc_yield() drops _usb_m between bulk chunks so HID/usb_step can run;
 * a second dev_cntl worker must not start a transfer on the same device
 * during that window. Serialize all dev_cntl requests across that yield. */
static pthread_mutex_t _devcntl_m = PTHREAD_MUTEX_INITIALIZER;

static void usb_lock(void) {
    pid_t self = gettid();
    pthread_mutex_lock(&_usb_m);
    while (_usb_owner != 0 && _usb_owner != self)
        pthread_cond_wait(&_usb_c, &_usb_m);
    _usb_owner = self;
    _usb_depth++;
    pthread_mutex_unlock(&_usb_m);
}

static void usb_unlock(void) {
    pthread_mutex_lock(&_usb_m);
    if (--_usb_depth == 0) {
        _usb_owner = 0;
        pthread_cond_broadcast(&_usb_c);
    }
    pthread_mutex_unlock(&_usb_m);
}

/* HID vdevice callbacks. These deliberately do NOT take usb_lock: usb_step
 * holds that lock for the whole duration of a failed hub attach (reset +
 * address timeouts, ~2s), and a consumer read blocked behind it would stall
 * report delivery for the entire window -- the mouse stutters even though
 * the wait-drain hook keeps polling reports into the queues. The subscriber
 * list and queues are serialized by libhid's own leaf mutex instead, so
 * reads/polls stay responsive while the transport lock is held. */
static int usb_hid_open(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node,
        int oflag, void* p) {
    return hid_vdev_open(dev, fd, from_pid, node, oflag, p);
}
static int usb_hid_close(vdevice_t* dev, int fd, int from_pid,
        ewokos_addr_t node, fsinfo_t* fsinfo, void* p) {
    return hid_vdev_close(dev, fd, from_pid, node, fsinfo, p);
}
static int usb_hid_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node,
        void* buf, int size, off_t offset, void* p) {
    return hid_vdev_read(dev, fd, from_pid, node, buf, size, offset, p);
}
static int usb_hid_fcntl(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
        int cmd, proto_t* in, proto_t* out, void* p) {
    return hid_vdev_fcntl(dev, fd, from_pid, info, cmd, in, out, p);
}
static uint32_t usb_hid_poll(vdevice_t* dev, int fd, int from_pid,
        fsinfo_t* node, void* p) {
    return hid_vdev_check_poll_events(dev, fd, from_pid, node, p);
}

#ifndef USB_MAX_INPUTS
#define USB_MAX_INPUTS 8
#endif
#ifndef USB_MAX_DEVS
#define USB_MAX_DEVS 16
#endif
#define USB_SCAN_INTERVAL_MS 1000u
/* active-loop pacing floor. Fast HID endpoints request 1-2ms reports and
   the x86 bsp poll floor is 2ms, so the active loop runs on the shortest
   tick quantisation available: on x86 usleep(400) wakes after one 976us
   tick, while usleep(2000) needs three ticks (~2.9ms) and delays every
   report pass. Keep the idle backoff inside one tick as well so a report
   completing after a quiet period is drained on the next tick instead of
   waiting out the multi-tick park; non-x86 BSPs keep their 8ms poll floor
   and idle ceiling. */
#if defined(USB_INPUT_FAST_POLL)
/* Orin's 1024Hz tick makes usleep(400) land on a single tick; polling at
   ~1ms instead of backing off to 8ms cuts idle keyboard wake latency. */
#define USB_IDLE_SLEEP_MIN_US 400u
#define USB_IDLE_SLEEP_MAX_US 900u
#elif defined(__x86_64__) || defined(__i386__)
#define USB_IDLE_SLEEP_MIN_US 400u
#define USB_IDLE_SLEEP_MAX_US 900u
#else
#define USB_IDLE_SLEEP_MIN_US 2000u
#define USB_IDLE_SLEEP_MAX_US 8000u
#endif
#define USB_NO_INPUT_SLEEP_US 20000u
/* powerd sleep fan-out: while the board is asleep the idle cadence rises to
   500ms and the hotplug scan relaxes to 5s so this core can stay PSCI-parked
   (the kernel re-park sweep is 200ms; an 8ms poll keeps it powered in WFI).
   A real report still snaps the backoff to the 2ms floor. */
#define USB_SLEEP_IDLE_MAX_US 500000u
#define USB_SLEEP_SCAN_INTERVAL_MS 5000u
#define USB_MAX_HUB_DEPTH 5

/* A touchpad that goes silent for this long while a contact was active is
   treated as lifted: some pads never send the final all-up report. Kept
   comfortably above a natural movement pause so a stopped finger that the
   pad still reports (or that merely idles for a frame or two) is not cut
   off, while a lifted finger always yields the release. */
#define TP_SILENCE_MS 300u
/* hub downstream-port bring-up: cap the bPwrOn2PwrGood wait, give
   slow-debouncing devices a grace window after power-good, and pace
   attach retries for ports whose first enumeration failed */
#define USB_HUB_PWR_WAIT_MAX_MS 500u
#define USB_HUB_CONNECT_GRACE_MS 300u
#define USB_HUB_RETRY_INTERVAL_MS 500u
#define USB_HUB_RETRY_MAX_MS      30000u
/* consecutive attach failures before a hub port is parked until a genuine
   replug: a permanently-dead device must not keep running the reset/address
   cycle on the HID poll thread forever */
#define USB_HUB_ATTACH_FAIL_MAX   8u
/* wall-clock bound on a failure streak: a dead port is parked within this
   window of its first failure no matter how slowly each attempt fails.
   The count alone (8 failures over 0.5->30s backoff) took ~90s to park. */
#define USB_HUB_ATTACH_FAIL_WINDOW_MS 10000u
/* scans of sustained absence before a reconnect counts as a genuine replug
   that fully re-arms (unparks) a port. Hub scans run at USB_SCAN_INTERVAL_MS
   (1s), so this is ~10s: the electrically flaky dead device drops only 2-3s
   after each failed reset and pops back, and treating that flap as a replug
   kept clearing the failure streak/window so the port never parked. */
#define USB_HUB_REPLUG_ABSENT_SCANS 10u
/* a hub that answers no port status at all for this many consecutive scan
   passes is treated as gone (see usb_hub_scan). More than one, because a
   single control transfer can fail on a busy bus and dropping a working
   hub over that would cost its children a needless re-enumeration */
#define USB_HUB_DEAD_POLLS 3u
/* root-port bring-up failures: after this many consecutive failures the
   whole controller is re-initialized (a wedged port state on some
   controllers only clears with a bring-up from scratch) */
#define USB_ENUM_FAIL_REINIT_AFTER 6u
/* backlog wake re-assert: an edge wake can be swallowed by a consumer
   parked in a generic token-0 IPC wait (see hid_backlog), so while a
   subscriber queue stays undrained its directed wake is re-fired at this
   cadence. Healthy consumers drain within a few ms, so this normally
   never fires */
#define USB_WAKE_REASSERT_MS 30u

/* an enumerated USB device (input device or hub) */
typedef struct {
    bool present;
    bool is_hub;
    bool unsupported;    /* enumerated, but no interface we can drive */
    uint8_t hub_ports;
    int8_t parent;       /* _devs index of parent hub, -1 = root port */
    uint8_t parent_port; /* hub port (1-based) when parent >= 0 */
    uint8_t depth;
    int root_port;       /* bsp flat root port this tree hangs off */
    int speed;           /* BSP_USB_SPEED_* */
    uint64_t port_retry_ms[9]; /* per hub port: next allowed attach retry */
    uint32_t port_retry_delay_ms[9]; /* exponential backoff per hub port */
    uint8_t port_fail_streak[9]; /* consecutive attach failures per hub port */
    uint64_t port_fail_first_ms[9]; /* first failure of the current streak */
    uint8_t port_disc_scans[9]; /* consecutive scans a hub port saw no connection */
    uint16_t port_conn_seen;   /* ports seen connected on the previous scan */
    uint8_t hub_dead_polls;    /* consecutive scans the hub answered nothing */
    bsp_usb_dev_t* hdev;
} usb_dev_t;

typedef struct {
    bool present;
    hid_input_type_t type;
    int8_t dev_idx; /* _devs index */
    uint8_t iface_num;
    uint8_t ep_addr;
    uint16_t max_packet;
    uint8_t report_len;
    uint8_t kbd_report_id;   /* report-ID keyboard / composite */
    uint8_t mouse_report_id; /* composite only */
    uint8_t joystick_report_id; /* composite: the gamepad collection's id */
    mouse_parser_t mouse;
    touch_parser_t touch;
    touch_mt_parser_t touch_mt;
    touchpad_parser_t touchpad;
    joystick_parser_t joystick;
    uint8_t last_report[HID_MAX_REPORT];
    uint8_t last_len;
    uint8_t last_mouse_btn;  /* buttons of the last dispatched mouse frame */
    js_evt_t last_js;        /* last dispatched joystick frame (dedupe) */
    bool last_js_valid;
    /* touchpad report-silence tracking: some pads stop sending entirely on
       finger lift instead of a final all-up report. usb_poll_inputs() turns
       that silence into a synthetic all-up frame so gesture clients always
       get the release. */
    uint64_t tp_last_activity_ms;
    bool tp_has_contact;
    bool tp_silence_fired;
} usb_input_dev_t;

static usb_dev_t _devs[USB_MAX_DEVS];
static usb_input_dev_t _inputs[USB_MAX_INPUTS];
static vdevice_t* _host_dev = NULL;
static uint64_t _next_scan_ms = 0;
static uint32_t _idle_sleep_us = USB_IDLE_SLEEP_MIN_US;
/* powerd sleep fan-out flag: set by the sleep/wake devcmd, read by usb_step */
static bool _usb_sleeping = false;
static uint32_t _enum_fail_streak = 0;
static uint64_t _next_reassert_ms = 0;

static inline uint16_t le16(const void* p) {
    const uint8_t* b = (const uint8_t*)p;
    return (uint16_t)b[0] | ((uint16_t)b[1] << 8);
}

/* ---------------- control request helpers on top of bsp_usb ---------------- */

static int usb_get_descriptor(bsp_usb_dev_t* hdev, uint8_t req_type,
        uint8_t desc_type, uint8_t index, uint16_t lang_or_iface,
        void* buf, uint16_t size) {
    usb_setup_pkt_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = req_type;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (uint16_t)((desc_type << 8) | index);
    setup.wIndex = lang_or_iface;
    setup.wLength = size;
    return bsp_usb_control_xfer(hdev, &setup, buf, true);
}

static int usb_set_configuration(bsp_usb_dev_t* hdev, uint8_t config) {
    usb_setup_pkt_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_STD_OUT;
    setup.bRequest = USB_REQ_SET_CONFIGURATION;
    setup.wValue = config;
    return bsp_usb_control_xfer(hdev, &setup, NULL, false);
}

static int usb_hid_set_protocol(bsp_usb_dev_t* hdev, uint8_t iface, uint8_t protocol) {
    usb_setup_pkt_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_CLASS_IFACE_OUT;
    setup.bRequest = USB_REQ_SET_PROTOCOL;
    setup.wValue = protocol; /* 0 = boot, 1 = report */
    setup.wIndex = iface;
    return bsp_usb_control_xfer(hdev, &setup, NULL, false);
}

static int usb_hid_set_idle(bsp_usb_dev_t* hdev, uint8_t iface) {
    usb_setup_pkt_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_CLASS_IFACE_OUT;
    setup.bRequest = USB_REQ_SET_IDLE;
    setup.wValue = 0; /* duration 0: report only on change */
    setup.wIndex = iface;
    return bsp_usb_control_xfer(hdev, &setup, NULL, false);
}

static int usb_hub_port_status(bsp_usb_dev_t* hdev, uint8_t port,
        uint16_t* status, uint16_t* change) {
    usb_setup_pkt_t setup;
    uint8_t buf[4];
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_CLASS_PORT_IN;
    setup.bRequest = USB_REQ_GET_STATUS;
    setup.wIndex = port;
    setup.wLength = 4;
    if (bsp_usb_control_xfer(hdev, &setup, buf, true) < 4) {
        return -1;
    }
    if (status != NULL) {
        *status = le16(buf);
    }
    if (change != NULL) {
        *change = le16(buf + 2);
    }
    return 0;
}

static int usb_hub_port_feature(bsp_usb_dev_t* hdev, uint8_t port,
        uint16_t feature, bool set) {
    usb_setup_pkt_t setup;
    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_CLASS_PORT_OUT;
    setup.bRequest = set ? USB_REQ_SET_FEATURE : USB_REQ_CLEAR_FEATURE;
    setup.wValue = feature;
    setup.wIndex = port;
    return bsp_usb_control_xfer(hdev, &setup, NULL, false);
}

/* ---------------- device table ---------------- */

static void usb_dev_remove(int idx);
static void usb_mtp_detach(bsp_usb_dev_t* hdev);

static int usb_dev_alloc(void) {
    for (int i = 0; i < USB_MAX_DEVS; ++i) {
        if (!_devs[i].present) {
            return i;
        }
    }
    /*
     * Parked unsupported devices (see usb_enumerate_device) hold their slot
     * on purpose, so reclaim one before giving up: a device we can actually
     * drive is always worth more than a stick we only keep to avoid
     * re-enumerating it. Never reclaim a device the bsp layer claimed
     * for mass storage though: its sector I/O would die mid-flight.
     */
    for (int i = 0; i < USB_MAX_DEVS; ++i) {
        if (_devs[i].unsupported && !bsp_usb_msc_attached(_devs[i].hdev) &&
                !bsp_usb_bt_attached(_devs[i].hdev) &&
                (bsp_usb_uvc_attached == NULL ||
                 !bsp_usb_uvc_attached(_devs[i].hdev))) {
            usb_dev_remove(i);
            return i;
        }
    }
    return -1;
}

static int usb_input_alloc(void) {
    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (!_inputs[i].present) {
            return i;
        }
    }
    return -1;
}

/* drop one device and every input riding on it */
static void usb_dev_remove(int idx) {
    if (idx < 0 || !_devs[idx].present) {
        return;
    }
    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (_inputs[i].present && _inputs[i].dev_idx == idx) {
            memset(&_inputs[i], 0, sizeof(_inputs[i]));
        }
    }
    bsp_usb_msc_detach(_devs[idx].hdev);
    bsp_usb_bt_detach(_devs[idx].hdev);
    usb_mtp_detach(_devs[idx].hdev);
    if (bsp_usb_uvc_detach != NULL)
        bsp_usb_uvc_detach(_devs[idx].hdev);
    if (bsp_usb_net_detach != NULL)
        bsp_usb_net_detach(_devs[idx].hdev);
    bsp_usb_device_detach(_devs[idx].hdev);
    memset(&_devs[idx], 0, sizeof(_devs[idx]));
}

/* remove a whole subtree: the device plus everything behind it (hubs) */
static void usb_dev_remove_tree(int idx) {
    for (int i = 0; i < USB_MAX_DEVS; ++i) {
        if (_devs[i].present && _devs[i].parent == idx) {
            usb_dev_remove_tree(i);
        }
    }
    usb_dev_remove(idx);
}

static void usb_root_remove(int root_port) {
    for (int i = 0; i < USB_MAX_DEVS; ++i) {
        if (_devs[i].present && _devs[i].parent < 0 &&
                _devs[i].root_port == root_port) {
            usb_dev_remove_tree(i);
        }
    }
}

/* ---------------- MTP (media transfer protocol) ---------------- */

#define MTP_TYPE_CMD   1
#define MTP_TYPE_DATA  2
#define MTP_TYPE_RESP  3
#define MTP_RESP_OK         0x2001
#define MTP_RESP_SESSION_OPEN 0x2019
#define MTP_OP_OPEN_SESSION      0x1002
#define MTP_OP_CLOSE_SESSION     0x1003
#define MTP_OP_GET_STORAGE_IDS   0x1004
#define MTP_OP_GET_STORAGE_INFO  0x1005
#define MTP_OP_GET_OBJECT_HANDLES 0x1007
#define MTP_OP_GET_OBJECT_INFO   0x1008
#define MTP_OP_DELETE_OBJECT     0x100B
#define MTP_OP_SEND_OBJECT_INFO  0x100C
#define MTP_OP_SEND_OBJECT       0x100D
#define MTP_OP_GET_PARTIAL_OBJECT 0x101B
#define MTP_MAX_XFER             (2u * 1024u * 1024u)

typedef struct {
    bool present;
    bool session;
    bsp_usb_dev_t* hdev;
    uint8_t ep_in;
    uint8_t ep_out;
    uint32_t txid;
    uint32_t storage_id;
    bool send_active;
    bool send_hdr_sent;
    uint32_t send_handle;
    uint32_t send_size;
    uint32_t send_sent;
    uint32_t send_txid;
} mtp_state_t;
static mtp_state_t _mtp;

static uint16_t mtp_le16(const uint8_t* p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t mtp_le32(const uint8_t* p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
            ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}
static void mtp_put16(uint8_t* p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void mtp_put32(uint8_t* p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static int mtp_bulk_out(const void* data, int len) {
    const uint8_t* p = (const uint8_t*)data;
    int done = 0;
    while (done < len) {
        int chunk = len - done;
        if (chunk > 65536)
            chunk = 65536;
        int n = bsp_usb_bulk_xfer(_mtp.hdev, _mtp.ep_out,
                (void*)(p + done), chunk, false);
        if (n <= 0)
            return -1;
        done += n;
    }
    return 0;
}
/* MTP bulk IN is stream oriented: issue full-size IN TDs and buffer the
 * result.  Requesting only the 12-byte container header makes the xHCI
 * TD shorter than one max-packet (1024) and trips a babble error. */
static uint8_t _mtp_in_buf[65536];
static int _mtp_in_pos;
static int _mtp_in_len;
static uint8_t _mtp_out_buf[65536];
static int mtp_bulk_out_hdr_data(const uint8_t* hdr, const uint8_t* data,
        uint32_t len) {
    uint32_t first = len;
    if (first > sizeof(_mtp_out_buf) - 12)
        first = (uint32_t)(sizeof(_mtp_out_buf) - 12);
    memcpy(_mtp_out_buf, hdr, 12);
    if (first > 0)
        memcpy(_mtp_out_buf + 12, data, first);
    if (mtp_bulk_out(_mtp_out_buf, (int)(12 + first)) != 0)
        return -1;
    if (len > first && mtp_bulk_out(data + first, (int)(len - first)) != 0)
        return -1;
    return 0;
}
static int mtp_bulk_in(void* data, int len) {
    uint8_t* p = (uint8_t*)data;
    int done = 0;
    while (done < len) {
        if (_mtp_in_pos < _mtp_in_len) {
            int n = _mtp_in_len - _mtp_in_pos;
            if (n > len - done)
                n = len - done;
            memcpy(p + done, _mtp_in_buf + _mtp_in_pos, (size_t)n);
            _mtp_in_pos += n;
            done += n;
            continue;
        }
        int n = bsp_usb_bulk_xfer(_mtp.hdev, _mtp.ep_in,
                _mtp_in_buf, (int)sizeof(_mtp_in_buf), true);
        if (n <= 0)
            return -1;
        _mtp_in_pos = 0;
        _mtp_in_len = n;
    }
    return 0;
}

static uint32_t mtp_next_txid(void) {
    uint32_t t = ++_mtp.txid;
    if (t == 0)
        t = ++_mtp.txid;
    return t;
}
static int mtp_send_cmd(uint16_t op, const uint32_t* params, int nparams,
        uint32_t txid) {
    uint8_t buf[12 + 5 * 4];
    uint16_t len = (uint16_t)(12 + nparams * 4);
    mtp_put32(buf, len);
    mtp_put16(buf + 4, MTP_TYPE_CMD);
    mtp_put16(buf + 6, op);
    mtp_put32(buf + 8, txid);
    for (int i = 0; i < nparams; ++i)
        mtp_put32(buf + 12 + i * 4, params[i]);
    return mtp_bulk_out(buf, len);
}
static int mtp_read_resp(uint16_t* code_out, uint32_t* params, int max_params,
        int* nparams) {
    uint8_t hdr[12];
    if (mtp_bulk_in(hdr, 12) != 0)
        return -1;
    uint32_t len = mtp_le32(hdr);
    uint16_t type = mtp_le16(hdr + 4);
    uint16_t code = mtp_le16(hdr + 6);
    if (type != MTP_TYPE_RESP || len < 12) {
        slog("usbhostd: mtp bad response type=%u len=%u code=%04x\n",
                type, len, code);
        return -1;
    }
    int rest = (int)(len - 12);
    int total = rest / 4;
    if (nparams != NULL)
        *nparams = total < max_params ? total : max_params;
    int np = total < max_params ? total : max_params;
    if (max_params > 0) {
        uint8_t pbuf[20];
        int need = total * 4;
        if (need > (int)sizeof(pbuf))
            need = sizeof(pbuf);
        if (need > 0 && mtp_bulk_in(pbuf, need) != 0)
            return -1;
        for (int i = 0; i < np; ++i)
            params[i] = mtp_le32(pbuf + i * 4);
        rest -= need;
    }
    if (rest > 0) {
        uint8_t tmp[32];
        while (rest > 0) {
            int n = rest > (int)sizeof(tmp) ? (int)sizeof(tmp) : rest;
            if (mtp_bulk_in(tmp, n) != 0)
                return -1;
            rest -= n;
        }
    }
    if (code_out != NULL)
        *code_out = code;
    return 0;
}
static int mtp_cmd_no_data(uint16_t op, const uint32_t* params, int nparams,
        uint16_t* code_out, uint32_t* rparams, int max_rparams, int* nrparams) {
    uint32_t txid = mtp_next_txid();
    if (mtp_send_cmd(op, params, nparams, txid) != 0)
        return -1;
    return mtp_read_resp(code_out, rparams, max_rparams, nrparams);
}
static int mtp_ensure_session(void) {
    if (!_mtp.present)
        return -1;
    if (_mtp.session)
        return 0;
    uint32_t p[1] = { 1 };
    uint16_t code = 0;
    uint32_t rp[5];
    int nrp = 0;
    if (mtp_cmd_no_data(MTP_OP_OPEN_SESSION, p, 1, &code, rp, 5, &nrp) != 0) {
        slog("usbhostd: mtp open_session transport failed\n");
        return -1;
    }
    if (code != MTP_RESP_OK && code != MTP_RESP_SESSION_OPEN) {
        slog("usbhostd: mtp open_session failed code=%04x\n", code);
        return -1;
    }
    _mtp.session = true;
    return 0;
}
static int mtp_cmd_data_in(uint16_t op, const uint32_t* params, int nparams,
        uint8_t** out, uint32_t* out_len) {
    if (mtp_ensure_session() != 0)
        return -1;
    uint32_t txid = mtp_next_txid();
    if (mtp_send_cmd(op, params, nparams, txid) != 0)
        return -1;
    uint8_t hdr[12];
    if (mtp_bulk_in(hdr, 12) != 0)
        return -1;
    uint32_t len = mtp_le32(hdr);
    uint16_t type = mtp_le16(hdr + 4);
    if (type == MTP_TYPE_RESP) {
        /* error before the data stage: consume response params */
        int rest = (int)len - 12;
        if (rest < 0)
            return -1;
        uint16_t code = mtp_le16(hdr + 6);
        uint8_t tmp[32];
        while (rest > 0) {
            int n = rest > (int)sizeof(tmp) ? (int)sizeof(tmp) : rest;
            if (mtp_bulk_in(tmp, n) != 0)
                return -1;
            rest -= n;
        }
        slog("usbhostd: mtp op=%04x failed response=%04x\n", op, code);
        return -1;
    }
    if (type != MTP_TYPE_DATA || len < 12) {
        slog("usbhostd: mtp op=%04x bad data type=%u len=%u\n", op, type, len);
        return -1;
    }
    uint32_t plen = len - 12;
    if (plen > MTP_MAX_XFER) {
        slog("usbhostd: mtp op=%04x data too large %u\n", op, plen);
        return -1;
    }
    uint8_t* buf = (uint8_t*)malloc(plen ? plen : 1);
    if (buf == NULL)
        return -1;
    if (plen > 0 && mtp_bulk_in(buf, (int)plen) != 0) {
        free(buf);
        return -1;
    }
    uint16_t code = 0;
    int nrp = 0;
    uint32_t rp[5];
    if (mtp_read_resp(&code, rp, 5, &nrp) != 0) {
        free(buf);
        return -1;
    }
    if (code != MTP_RESP_OK) {
        slog("usbhostd: mtp op=%04x response=%04x\n", op, code);
        free(buf);
        return -1;
    }
    *out = buf;
    *out_len = plen;
    return 0;
}
static int mtp_cmd_data_out(uint16_t op, const uint32_t* params, int nparams,
        const void* data, uint32_t len, uint16_t* code_out,
        uint32_t* rparams, int max_rparams, int* nrparams) {
    if (mtp_ensure_session() != 0)
        return -1;
    uint32_t txid = mtp_next_txid();
    if (mtp_send_cmd(op, params, nparams, txid) != 0)
        return -1;
    uint8_t hdr[12];
    mtp_put32(hdr, 12 + len);
    mtp_put16(hdr + 4, MTP_TYPE_DATA);
    mtp_put16(hdr + 6, op);
    mtp_put32(hdr + 8, txid);
    if (mtp_bulk_out_hdr_data(hdr, (const uint8_t*)data, len) != 0)
        return -1;
    return mtp_read_resp(code_out, rparams, max_rparams, nrparams);
}
static int mtp_get_string(const uint8_t* buf, int len, int off,
        char* out, int outmax) {
    if (off >= len)
        return -1;
    int n = buf[off++];
    if (off + n * 2 > len)
        return -1;
    int j = 0;
    for (int i = 0; i < n; ++i) {
        uint16_t ch = mtp_le16(buf + off + i * 2);
        if (ch == 0)
            break;
        if (j < outmax - 1)
            out[j++] = (ch >= 32 && ch < 127) ? (char)ch : '?';
    }
    out[j] = 0;
    return off + n * 2;
}
static int mtp_put_string(uint8_t* buf, int max, int off, const char* s) {
    int n = (int)strlen(s);
    if (n > 254)
        n = 254;
    if (off + 1 + (n + 1) * 2 > max)
        return -1;
    buf[off++] = (uint8_t)(n + 1); /* includes the UTF-16 NUL terminator */
    for (int i = 0; i < n; ++i) {
        buf[off++] = (uint8_t)s[i];
        buf[off++] = 0;
    }
    buf[off++] = 0;
    buf[off++] = 0;
    return off;
}

static bool usb_mtp_from_cfg(const uint8_t* cfg, int len,
        uint8_t* ep_in, uint8_t* ep_out, uint16_t* mps_in, uint16_t* mps_out) {
    const usb_iface_desc_t* iface = NULL;
    bool in_mtp = false;
    *ep_in = 0;
    *ep_out = 0;
    *mps_in = 0;
    *mps_out = 0;
    for (int off = 0; off + 2 <= len; ) {
        uint8_t dlen = cfg[off];
        uint8_t type = cfg[off + 1];
        if (dlen < 2 || off + dlen > len)
            break;
        if (type == USB_DESC_INTERFACE &&
                dlen >= sizeof(usb_iface_desc_t)) {
            iface = (const usb_iface_desc_t*)(cfg + off);
            in_mtp = iface->bInterfaceClass == 0x06 &&
                    iface->bInterfaceSubClass == 0x01 &&
                    iface->bInterfaceProtocol == 0x01;
        }
        else if (type == USB_DESC_ENDPOINT && in_mtp &&
                dlen >= sizeof(usb_ep_desc_t)) {
            const usb_ep_desc_t* ep = (const usb_ep_desc_t*)(cfg + off);
            if ((ep->bmAttributes & 0x3u) == USB_ENDPOINT_XFER_BULK) {
                if ((ep->bEndpointAddress & USB_ENDPOINT_IN) != 0) {
                    *ep_in = ep->bEndpointAddress;
                    *mps_in = (uint16_t)(ep->wMaxPacketSize & 0x7ffu);
                }
                else {
                    *ep_out = ep->bEndpointAddress;
                    *mps_out = (uint16_t)(ep->wMaxPacketSize & 0x7ffu);
                }
            }
        }
        off += dlen;
    }
    return *ep_in != 0 && *ep_out != 0;
}
static bool usb_mtp_claim(bsp_usb_dev_t* hdev, const uint8_t* cfg, int len) {
    if (_mtp.present)
        return false;
    uint8_t ep_in, ep_out;
    uint16_t mps_in, mps_out;
    if (!usb_mtp_from_cfg(cfg, len, &ep_in, &ep_out, &mps_in, &mps_out))
        return false;
    if (bsp_usb_bulk_open(hdev, ep_in, mps_in ? mps_in : 512) != 0 ||
            bsp_usb_bulk_open(hdev, ep_out, mps_out ? mps_out : 512) != 0) {
        slog("usbhostd: mtp bulk endpoint open failed in=%02x out=%02x\n",
                ep_in, ep_out);
        return false;
    }
    memset(&_mtp, 0, sizeof(_mtp));
    _mtp_in_pos = 0;
    _mtp_in_len = 0;
    _mtp.present = true;
    _mtp.hdev = hdev;
    _mtp.ep_in = ep_in;
    _mtp.ep_out = ep_out;
    slog("usbhostd: mtp claimed ep_in=%02x ep_out=%02x mps=%u/%u\n",
            ep_in, ep_out, mps_in, mps_out);
    return true;
}
static void usb_mtp_detach(bsp_usb_dev_t* hdev) {
    if (_mtp.present && _mtp.hdev == hdev) {
        if (_mtp.session) {
            uint32_t txid = mtp_next_txid();
            uint8_t buf[12];
            mtp_put32(buf, 12);
            mtp_put16(buf + 4, MTP_TYPE_CMD);
            mtp_put16(buf + 6, MTP_OP_CLOSE_SESSION);
            mtp_put32(buf + 8, txid);
            (void)mtp_bulk_out(buf, 12);
        }
        memset(&_mtp, 0, sizeof(_mtp));
        _mtp_in_pos = 0;
        _mtp_in_len = 0;
    }
}

static int mtp_select_storage(void) {
    if (_mtp.storage_id != 0)
        return 0;
    if (mtp_ensure_session() != 0)
        return -1;
    uint8_t* data = NULL;
    uint32_t len = 0;
    if (mtp_cmd_data_in(MTP_OP_GET_STORAGE_IDS, NULL, 0, &data, &len) != 0)
        return -1;
    if (len < 4) {
        free(data);
        return -1;
    }
    uint32_t count = mtp_le32(data);
    if (count == 0 || 4 + count * 4 > len) {
        slog("usbhostd: mtp bad storage ids count=%u len=%u\n", count, len);
        free(data);
        return -1;
    }
    _mtp.storage_id = mtp_le32(data + 4);
    slog("usbhostd: mtp storages=%u first=%08x\n", count, _mtp.storage_id);
    free(data);
    return 0;
}
static int mtp_fill_info(mtp_info_t* info) {
    memset(info, 0, sizeof(*info));
    if (!_mtp.present)
        return -1;
    if (mtp_ensure_session() != 0 || mtp_select_storage() != 0)
        return -1;
    uint32_t p[1] = { _mtp.storage_id };
    uint8_t* data = NULL;
    uint32_t len = 0;
    if (mtp_cmd_data_in(MTP_OP_GET_STORAGE_INFO, p, 1, &data, &len) != 0)
        return -1;
    if (len < 26) {
        free(data);
        return -1;
    }
    info->present = 1;
    info->storage_id = _mtp.storage_id;
    info->max_capacity = (uint64_t)mtp_le32(data + 6) |
            ((uint64_t)mtp_le32(data + 10) << 32);
    info->free_space = (uint64_t)mtp_le32(data + 14) |
            ((uint64_t)mtp_le32(data + 18) << 32);
    mtp_get_string(data, (int)len, 26, info->description,
            sizeof(info->description));
    free(data);
    return 0;
}

static int mtp_send_begin(uint32_t parent, const char* name, uint32_t size,
        uint32_t* handle) {
    if (mtp_select_storage() != 0)
        return -1;
    uint8_t obj[512];
    memset(obj, 0, sizeof(obj));
    mtp_put32(obj + 0, _mtp.storage_id);
    mtp_put16(obj + 4, 0x3000);
    mtp_put32(obj + 8, size);
    mtp_put32(obj + 38, parent);
    int off = 52;
    off = mtp_put_string(obj, sizeof(obj), off, name);
    if (off < 0) return -1;
    off = mtp_put_string(obj, sizeof(obj), off, "");
    if (off < 0) return -1;
    off = mtp_put_string(obj, sizeof(obj), off, "");
    if (off < 0) return -1;
    off = mtp_put_string(obj, sizeof(obj), off, "");
    if (off < 0) return -1;
    uint32_t p[2] = { _mtp.storage_id, parent };
    uint16_t code = 0;
    uint32_t rp[5];
    int nrp = 0;
    if (mtp_cmd_data_out(MTP_OP_SEND_OBJECT_INFO, p, 2, obj,
            (uint32_t)off, &code, rp, 5, &nrp) != 0 || code != MTP_RESP_OK)
        return -1;
    uint32_t obj_handle = nrp >= 3 ? rp[2] : 0;
    uint32_t txid = mtp_next_txid();
    if (mtp_send_cmd(MTP_OP_SEND_OBJECT, NULL, 0, txid) != 0)
        return -1;
    _mtp.send_active = true;
    _mtp.send_hdr_sent = false;
    _mtp.send_handle = obj_handle;
    _mtp.send_size = size;
    _mtp.send_sent = 0;
    _mtp.send_txid = txid;
    *handle = obj_handle;
    return 0;
}
static int mtp_send_send_hdr(void) {
    uint8_t hdr[12];
    mtp_put32(hdr, 12 + _mtp.send_size);
    mtp_put16(hdr + 4, MTP_TYPE_DATA);
    mtp_put16(hdr + 6, MTP_OP_SEND_OBJECT);
    mtp_put32(hdr + 8, _mtp.send_txid);
    if (mtp_bulk_out(hdr, 12) != 0)
        return -1;
    _mtp.send_hdr_sent = true;
    return 0;
}
static int mtp_send_end(void) {
    if (!_mtp.send_active || _mtp.send_sent != _mtp.send_size)
        return -1;
    if (!_mtp.send_hdr_sent && mtp_send_send_hdr() != 0)
        return -1;
    uint16_t code = 0;
    if (mtp_read_resp(&code, NULL, 0, NULL) != 0 || code != MTP_RESP_OK) {
        slog("usbhostd: mtp send_object resp=%04x\n", code);
        _mtp.send_active = false;
        return -1;
    }
    _mtp.send_active = false;
    return 0;
}

static int mtp_dev_cntl(vdevice_t* vdev, int from_pid, int cmd,
        proto_t* in, proto_t* out) {
    (void)vdev;
    (void)from_pid;
    switch (cmd) {
    case MTP_CMD_INFO: {
        mtp_info_t info;
        if (mtp_fill_info(&info) != 0)
            info.present = 0;
        PF->add(out, &info, sizeof(info));
        return 0;
    }
    case MTP_CMD_HANDLES: {
        uint32_t storage = (uint32_t)proto_read_int(in);
        uint32_t parent = (uint32_t)proto_read_int(in);
        if (storage == 0 && mtp_select_storage() != 0)
            return -1;
        if (storage == 0)
            storage = _mtp.storage_id;
        uint32_t p[3] = { storage, 0, parent };
        uint8_t* data = NULL;
        uint32_t len = 0;
        if (mtp_cmd_data_in(MTP_OP_GET_OBJECT_HANDLES, p, 3,
                &data, &len) != 0)
            return -1;
        if (len < 4) {
            free(data);
            return -1;
        }
        uint32_t count = mtp_le32(data);
        if (count > MTP_MAX_HANDLES)
            count = MTP_MAX_HANDLES;
        if (4 + count * 4 > len)
            count = (len - 4) / 4;
        PF->addi(out, (int)count);
        for (uint32_t i = 0; i < count; ++i)
            PF->addi(out, (int)mtp_le32(data + 4 + i * 4));
        free(data);
        return 0;
    }
    case MTP_CMD_OBJINFO: {
        uint32_t handle = (uint32_t)proto_read_int(in);
        uint32_t p[1] = { handle };
        uint8_t* data = NULL;
        uint32_t len = 0;
        if (mtp_cmd_data_in(MTP_OP_GET_OBJECT_INFO, p, 1, &data, &len) != 0)
            return -1;
        mtp_objinfo_t oi;
        memset(&oi, 0, sizeof(oi));
        if (len < 52) {
            free(data);
            return -1;
        }
        oi.handle = handle;
        oi.format = mtp_le16(data + 4);
        oi.size = mtp_le32(data + 8);
        oi.parent = mtp_le32(data + 38);
        mtp_get_string(data, (int)len, 52, oi.name, sizeof(oi.name));
        free(data);
        PF->add(out, &oi, sizeof(oi));
        return 0;
    }
    case MTP_CMD_READ: {
        uint32_t handle = (uint32_t)proto_read_int(in);
        uint32_t offset = (uint32_t)proto_read_int(in);
        uint32_t length = (uint32_t)proto_read_int(in);
        if (length > MTP_MAX_XFER)
            length = MTP_MAX_XFER;
        uint32_t p[3] = { handle, offset, length };
        uint8_t* data = NULL;
        uint32_t len = 0;
        if (mtp_cmd_data_in(MTP_OP_GET_PARTIAL_OBJECT, p, 3,
                &data, &len) != 0)
            return -1;
        if (len > length)
            len = length;
        if (len > 0)
            PF->add(out, data, len);
        free(data);
        return 0;
    }
    case MTP_CMD_DELETE: {
        uint32_t handle = (uint32_t)proto_read_int(in);
        uint32_t p[1] = { handle };
        uint16_t code = 0;
        if (mtp_cmd_no_data(MTP_OP_DELETE_OBJECT, p, 1, &code,
                NULL, 0, NULL) != 0 || code != MTP_RESP_OK) {
            slog("usbhostd: mtp delete failed code=%04x\n", code);
            return -1;
        }
        return 0;
    }
    case MTP_CMD_SEND_BEGIN: {
        uint32_t parent = (uint32_t)proto_read_int(in);
        uint32_t size = (uint32_t)proto_read_int(in);
        int32_t nlen = 0;
        void* np = proto_read(in, &nlen);
        if (np == NULL || nlen <= 0 || nlen >= MTP_MAX_NAME)
            return -1;
        char name[MTP_MAX_NAME];
        memcpy(name, np, (size_t)nlen);
        name[nlen] = 0;
        uint32_t handle = 0;
        if (mtp_send_begin(parent, name, size, &handle) != 0) {
            slog("usbhostd: mtp send_begin failed name=%s size=%u\n", name, size);
            return -1;
        }
        PF->addi(out, (int)handle);
        return 0;
    }
    case MTP_CMD_SEND_DATA: {
        int32_t dlen = 0;
        void* d = proto_read(in, &dlen);
        if (!_mtp.send_active || d == NULL || dlen < 0 ||
                _mtp.send_sent + (uint32_t)dlen > _mtp.send_size)
            return -1;
        if (dlen > 0) {
            if (!_mtp.send_hdr_sent) {
                uint8_t hdr[12];
                mtp_put32(hdr, 12 + _mtp.send_size);
                mtp_put16(hdr + 4, MTP_TYPE_DATA);
                mtp_put16(hdr + 6, MTP_OP_SEND_OBJECT);
                mtp_put32(hdr + 8, _mtp.send_txid);
                if (mtp_bulk_out_hdr_data(hdr, (const uint8_t*)d,
                        (uint32_t)dlen) != 0)
                    return -1;
                _mtp.send_hdr_sent = true;
            }
            else if (mtp_bulk_out(d, dlen) != 0) {
                return -1;
            }
        }
        _mtp.send_sent += (uint32_t)dlen;
        PF->addi(out, dlen);
        return 0;
    }
    case MTP_CMD_SEND_END:
        if (mtp_send_end() != 0)
            return -1;
        PF->addi(out, (int)_mtp.send_handle);
        return 0;
    default:
        return -1;
    }
}

/* ---------------- HID candidate parsing/registration ---------------- */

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

/* open the interrupt endpoint and fill the common input slot fields */
static int usb_input_setup(int dev_idx, const hid_candidate_t* cand,
        hid_input_type_t type) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    uint16_t mps = cand->max_packet == 0 ? 8 : cand->max_packet;
    int slot;

    if (mps > HID_MAX_REPORT) {
        mps = HID_MAX_REPORT;
    }
    slot = usb_input_alloc();
    if (slot < 0) {
        slog("usbhostd: register %s failed no_slot iface=%u\n",
                hid_input_type_name(type), cand->iface_num);
        return -1;
    }
    int open_ret = bsp_usb_int_in_open(hdev, cand->ep_addr, mps, cand->interval);
    slog("usbhostd: hid endpoint type=%s dev=%d iface=%u ep=%02x mps=%u interval=%u open=%d\n",
            hid_input_type_name(type), dev_idx, cand->iface_num,
            cand->ep_addr, mps, cand->interval, open_ret);
    if (open_ret != 0) {
        slog("usbhostd: register %s failed ep_open iface=%u ep=%02x\n",
                hid_input_type_name(type), cand->iface_num, cand->ep_addr);
        return -1;
    }
    memset(&_inputs[slot], 0, sizeof(_inputs[slot]));
    _inputs[slot].present = true;
    _inputs[slot].type = type;
    _inputs[slot].dev_idx = (int8_t)dev_idx;
    _inputs[slot].iface_num = cand->iface_num;
    _inputs[slot].ep_addr = cand->ep_addr;
    _inputs[slot].max_packet = mps;
    return slot;
}

static int usb_register_keyboard(int dev_idx, const hid_candidate_t* cand,
        uint8_t kbd_rid) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    int slot;

    /* Set_Protocol is only defined for boot-subclass interfaces; non-boot
       interfaces default to Report protocol and must not receive it.
       Report IDs only exist in Report protocol, so a boot interface whose
       descriptor carries one must run in Report protocol or the IDs are
       silently dropped from every report. */
    if (cand->subclass == USB_SUBCLASS_BOOT) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, kbd_rid != 0 ? 1 : 0);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_KEYBOARD);
    if (slot < 0) {
        return -1;
    }
    _inputs[slot].kbd_report_id = kbd_rid;
    if (kbd_rid != 0) {
        /* the endpoint may also carry other collections (consumer/media):
           request full packets and filter by report ID when polling */
        _inputs[slot].report_len = (uint8_t)_inputs[slot].max_packet;
    }
    else {
        _inputs[slot].report_len = 8;
    }
    slog("usbhostd: register keyboard slot=%d dev=%d iface=%u ep=%02x interval=%u maxpkt=%u rid=%u\n",
            slot, dev_idx, cand->iface_num, cand->ep_addr, cand->interval,
            cand->max_packet, kbd_rid);
    return 0;
}

static int usb_register_mouse(int dev_idx, const hid_candidate_t* cand, const mouse_parser_t* parser) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    bool boot = cand->subclass == USB_SUBCLASS_BOOT;
    uint16_t mps = cand->max_packet == 0 ? 8 : cand->max_packet;
    bool use_parser;
    int slot;

    /* A wrong parser result (garbled descriptor read, unusual descriptor)
       makes normalize decode X/Y from the wrong bits -- typically X still
       looks fine while Y reads a padding/wheel field and stays 0 or barely
       moves. Only trust the parser when the layout is plausible. strict is
       used for boot interfaces where we can fall back to the guaranteed
       [btn,dx,dy,wheel] boot layout instead. */
    use_parser = parser != NULL && parser->valid &&
            mouse_parser_sane(parser, mps, boot);
    if (parser != NULL && parser->valid && !use_parser) {
        slog("usbhostd: mouse parser rejected dev=%d iface=%u rid=%u bytes=%u btn=%d/%d,%d/%d,%d/%d x=%d/%d y=%d/%d wheel=%d/%d maxpkt=%u fallback=%s\n",
                dev_idx, cand->iface_num, parser->report_id, parser->report_bytes,
                parser->button_bit[0], parser->button_size[0],
                parser->button_bit[1], parser->button_size[1],
                parser->button_bit[2], parser->button_size[2],
                parser->x_bit, parser->x_size, parser->y_bit, parser->y_size,
                parser->wheel_bit, parser->wheel_size, cand->max_packet,
                boot ? "boot" : "raw");
    }
    /* Set_Protocol is only defined for boot-subclass interfaces; non-boot
       interfaces default to Report protocol and must not receive it.
       When the parser is not trusted a boot mouse is kept in boot protocol
       so the raw [btn,dx,dy,wheel] layout stays valid. */
    if (boot) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, use_parser ? 1 : 0);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_MOUSE);
    if (slot < 0) {
        return -1;
    }
    if (use_parser) {
        _inputs[slot].mouse = *parser;
        _inputs[slot].report_len = parser->report_bytes;
        slog("usbhostd: register mouse slot=%d dev=%d iface=%u ep=%02x report_id=%u report_len=%u maxpkt=%u btn=%d/%d,%d/%d,%d/%d x=%d/%d y=%d/%d wheel=%d/%d%s\n",
                slot, dev_idx, cand->iface_num, cand->ep_addr,
                parser->report_id, parser->report_bytes, cand->max_packet,
                parser->button_bit[0], parser->button_size[0],
                parser->button_bit[1], parser->button_size[1],
                parser->button_bit[2], parser->button_size[2],
                parser->x_bit, parser->x_size, parser->y_bit, parser->y_size,
                parser->wheel_bit, parser->wheel_size,
                mouse_parser_is_absolute(parser) ? " [absolute->touch]" : "");
    }
    else {
        _inputs[slot].report_len = cand->max_packet > 0 ? (uint8_t)_inputs[slot].max_packet : 4;
        slog("usbhostd: register mouse slot=%d dev=%d iface=%u ep=%02x interval=%u maxpkt=%u raw\n",
                slot, dev_idx, cand->iface_num, cand->ep_addr, cand->interval, cand->max_packet);
    }
    return 0;
}

static int usb_register_composite(int dev_idx, const hid_candidate_t* cand,
        uint8_t kbd_id, uint8_t mouse_id, const mouse_parser_t* parser,
        const joystick_parser_t* joy) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    int slot;

    /* report IDs only exist in Report protocol; boot protocol would strip
       the mouse collection entirely */
    if (cand->subclass == USB_SUBCLASS_BOOT) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, 1);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_COMPOSITE);
    if (slot < 0) {
        return -1;
    }
    /* variable-size reports: always request a full packet */
    _inputs[slot].report_len = (uint8_t)_inputs[slot].max_packet;
    _inputs[slot].kbd_report_id = kbd_id;
    _inputs[slot].mouse_report_id = mouse_id;
    if (parser != NULL && parser->valid) {
        if (mouse_parser_sane(parser, cand->max_packet, false)) {
            _inputs[slot].mouse = *parser;
        }
        else {
            slog("usbhostd: composite mouse parser rejected dev=%d iface=%u rid=%u bytes=%u x=%d/%d y=%d/%d maxpkt=%u\n",
                    dev_idx, cand->iface_num, parser->report_id, parser->report_bytes,
                    parser->x_bit, parser->x_size, parser->y_bit, parser->y_size,
                    cand->max_packet);
        }
    }
    /* a composite device (e.g. the uConsole keyboard) may also multiplex a
       joystick/gamepad collection behind its own report id on the very same
       interrupt endpoint; carry its parser so the poll loop can route it */
    if (joy != NULL && joy->valid && joy->report_id != kbd_id &&
            joy->report_id != mouse_id) {
        _inputs[slot].joystick = *joy;
        _inputs[slot].joystick_report_id = joy->report_id;
    }
    slog("usbhostd: register composite slot=%d dev=%d iface=%u ep=%02x kbd_id=%u mouse_id=%u mouse_len=%u joy_id=%u\n",
            slot, dev_idx, cand->iface_num, cand->ep_addr, kbd_id, mouse_id,
            _inputs[slot].mouse.valid ? _inputs[slot].mouse.report_bytes : 0,
            _inputs[slot].joystick_report_id);
    return 0;
}

static int usb_register_touch(int dev_idx, const hid_candidate_t* cand,
        const touch_parser_t* parser, const touch_mt_parser_t* mt) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    int slot;

    /*
     * Some USB touch panels advertise boot-mouse compatibility on the
     * interface descriptor, but their real touch data is only available
     * in Report protocol. Keep them out of Boot protocol here.
     */
    if (cand->subclass == USB_SUBCLASS_BOOT) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, 1);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_TOUCH);
    if (slot < 0) {
        return -1;
    }
    if (mt != NULL && mt->valid) {
        _inputs[slot].report_len = mt->report_bytes;
        _inputs[slot].touch_mt = *mt;
        slog("usbhostd: register touch slot=%d dev=%d iface=%u ep=%02x report_id=%u report_len=%u contacts=%d tip=%d x=%d y=%d\n",
                slot, dev_idx, cand->iface_num, cand->ep_addr, mt->report_id,
                mt->report_bytes, mt->max_contacts, mt->tip_bit, mt->x_bit, mt->y_bit);
        return 0;
    }
    _inputs[slot].report_len = parser->report_bytes;
    _inputs[slot].touch = *parser;
    slog("usbhostd: register touch slot=%d dev=%d iface=%u ep=%02x report_id=%u report_len=%u tip=%d x=%d y=%d\n",
            slot, dev_idx, cand->iface_num, cand->ep_addr, parser->report_id,
            parser->report_bytes, parser->tip_bit, parser->x_bit, parser->y_bit);
    return 0;
}

/* Wrap a legacy single-contact touch event (7 bytes: tip, x, y) into the
   multi-contact frame hid_touchd reads: one slot, contact id 0. */
static void touch_wrap_legacy(const uint8_t* evt, uint8_t* out) {
    touch_mt_evt_t frame;
    memset(&frame, 0, sizeof(frame));
    frame.contact_count = 1;
    frame.contacts[0].id = 0;
    frame.contacts[0].tip = evt[0];
    frame.contacts[0].x = le16(evt + 1);
    frame.contacts[0].y = le16(evt + 3);
    memcpy(out, &frame, sizeof(frame));
}

/* Absolute-coordinate mouse presented as touch: normalize, wrap into the
   multi-contact frame and dispatch, so hid_touchd reads one format from
   every touch source. */
static void usb_dispatch_mouse_touch(usb_input_dev_t* in,
        const uint8_t* report, int ret, bool* any_edge) {
    uint8_t evt[HID_POINTER_EVENT_SIZE];
    uint8_t frame[HID_TOUCH_EVENT_SIZE];
    if (mouse_normalize_as_touch(&in->mouse, report, ret, evt) ==
            HID_POINTER_EVENT_SIZE) {
        touch_wrap_legacy(evt, frame);
        if (hid_dispatch_evt(HID_REPORT_ID_TOUCH, frame,
                HID_TOUCH_EVENT_SIZE)) {
            *any_edge = true;
        }
    }
}

/* Register a Precision Touchpad digitizer interface: one interrupt source
   whose report descriptor drives the multi-contact touchpad parser. The
   endpoint may also carry the pad's button/mouse report (report id 1), so
   request a full packet and filter by report id when polling. */
static int usb_register_touchpad(int dev_idx, const hid_candidate_t* cand,
        const touchpad_parser_t* parser) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    int slot;

    if (cand->subclass == USB_SUBCLASS_BOOT) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, 1);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_TOUCHPAD);
    if (slot < 0) {
        return -1;
    }
    /* the endpoint may multiplex the mouse/button report: request full
       packets and filter by report id when polling */
    _inputs[slot].report_len = (uint8_t)_inputs[slot].max_packet;
    _inputs[slot].touchpad = *parser;
    _inputs[slot].tp_last_activity_ms = kernel_tic_ms(0);
    slog("usbhostd: register touchpad slot=%d dev=%d iface=%u ep=%02x report_id=%u report_len=%u contacts=%d slot_bits=%d x=%d y=%d\n",
            slot, dev_idx, cand->iface_num, cand->ep_addr, parser->report_id,
            parser->report_bytes, parser->max_contacts, parser->slot_bits,
            parser->x_bit, parser->y_bit);
    return 0;
}

/* A standalone joystick/gamepad interface. Its reports are variable-size and
   (when the descriptor declares one) prefixed by a report id, so request a
   full packet and let the descriptor-driven normalizer pick the fields out. */
static int usb_register_joystick(int dev_idx, const hid_candidate_t* cand,
        const joystick_parser_t* parser) {
    bsp_usb_dev_t* hdev = _devs[dev_idx].hdev;
    int slot;

    if (cand->subclass == USB_SUBCLASS_BOOT) {
        (void)usb_hid_set_protocol(hdev, cand->iface_num, 1);
    }
    (void)usb_hid_set_idle(hdev, cand->iface_num);
    slot = usb_input_setup(dev_idx, cand, HID_INPUT_JOYSTICK);
    if (slot < 0) {
        return -1;
    }
    _inputs[slot].joystick = *parser;
    _inputs[slot].joystick_report_id = parser->report_id;
    /* variable-size reports: always request a full packet */
    _inputs[slot].report_len = (uint8_t)_inputs[slot].max_packet;
    slog("usbhostd: register joystick slot=%d dev=%d iface=%u ep=%02x report_id=%u report_len=%u btn=%d/%dx%d hat=%d maxpkt=%u\n",
            slot, dev_idx, cand->iface_num, cand->ep_addr, parser->report_id,
            _inputs[slot].report_len, parser->button_bit, parser->button_size,
            parser->button_count, parser->hat_bit, cand->max_packet);
    return 0;
}

/* ---------------- enumeration ---------------- */

static int usb_enumerate_hub(int dev_idx);

/* A mass-storage interface that is visible in the configuration descriptor
 * but cannot complete BOT setup is usually a Type-C disk still powering up.
 * Keep that case distinguishable from ordinary unsupported USB devices so the
 * root-port scan can tear it down and enumerate it again. */
static bool usb_config_has_msc(const uint8_t* cfg, uint16_t len) {
    for (uint16_t off = 0; off + 2 <= len; ) {
        uint8_t dlen = cfg[off];
        uint8_t dtype = cfg[off + 1];
        if (dlen < 2 || off + dlen > len)
            break;
        if (dtype == USB_DESC_INTERFACE && dlen >= sizeof(usb_iface_desc_t)) {
            const usb_iface_desc_t* iface =
                    (const usb_iface_desc_t*)(cfg + off);
            if (iface->bInterfaceClass == USB_CLASS_MSC &&
                    iface->bInterfaceProtocol == USB_MSC_PROTO_BBB &&
                    (iface->bInterfaceSubClass == USB_MSC_SUBCLASS_SCSI ||
                     iface->bInterfaceSubClass == USB_MSC_SUBCLASS_UFI)) {
                return true;
            }
        }
        off += dlen;
    }
    return false;
}

/*
 * Enumerate one freshly reset device. parent < 0 means it sits on bsp root
 * port root_port; otherwise it hangs off _devs[parent] hub port hub_port.
 * speed is BSP_USB_SPEED_*. Returns the number of registered inputs (a hub
 * counts its children), or < 0 on failure.
 */
static int usb_enumerate_device(int root_port, int speed, int parent, int hub_port) {
    usb_device_desc_t dev_desc;
    uint8_t cfg_head[9];
    uint8_t* cfg_buf = NULL;
    uint16_t total_len;
    int cand_count;
    hid_candidate_t candidates[USB_MAX_CANDIDATES];
    int registered = 0;
    bool msc_probe_failed = false;
    int dev_idx;
    uint8_t depth = parent >= 0 ? _devs[parent].depth + 1 : 0;

    bsp_usb_dev_t* hdev = bsp_usb_device_attach(root_port, speed,
            parent >= 0 ? _devs[parent].hdev : NULL, hub_port);
    if (hdev == NULL) {
        /* the bsp layer refuses or fails SET_ADDRESS here, and for a device
           behind a hub this used to be the one silent spot in the whole
           walk: the hub stays registered, the child is simply never seen
           again, and "keyboard does nothing" arrives with no log at all.
           A permanently-failing port retries forever, so rate-limit this
           failure to one line per window instead of flooding /dev/log. */
        static uint64_t last_attach_fail_ms;
        uint64_t now_ms = kernel_tic_ms(0);
        if (now_ms - last_attach_fail_ms >= 5000u) {
            last_attach_fail_ms = now_ms;
            slog("usbhostd: enumerate attach_failed root=%d speed=%d parent=%d hub_port=%u\n",
                    root_port, speed, parent, hub_port);
        }
        return -1;
    }
    /* claim a slot only AFTER attach succeeded: usb_dev_alloc() reclaims a
       parked unsupported device when the table is full, and doing that for
       an attach that then fails evicted the parked device on every retry
       cycle, forcing the hub scan to re-enumerate it each time (periodic
       poll-thread stalls while a dead port kept retrying). */
    dev_idx = usb_dev_alloc();
    if (dev_idx < 0) {
        bsp_usb_device_detach(hdev);
        slog("usbhostd: enumerate no_dev_slot\n");
        return -1;
    }
    usb_dev_t* dev = &_devs[dev_idx];
    memset(dev, 0, sizeof(*dev));
    dev->hdev = hdev;
    dev->present = true;
    dev->parent = (int8_t)parent;
    dev->parent_port = (uint8_t)(parent >= 0 ? hub_port : 0);
    dev->depth = depth;
    dev->root_port = root_port;
    dev->speed = speed;

    /* first 8 bytes reveal bMaxPacketSize0 before the full descriptor */
    memset(&dev_desc, 0, sizeof(dev_desc));
    if (usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IN,
            USB_DESC_DEVICE, 0, 0, &dev_desc, 8) < 8) {
        slog("usbhostd: enumerate get_desc8_failed root=%d\n", root_port);
        usb_dev_remove(dev_idx);
        return -1;
    }
    if (bsp_usb_device_update_mps0(dev->hdev, dev_desc.bMaxPacketSize0) != 0) {
        slog("usbhostd: enumerate update_mps0_failed mps0=%u\n",
                dev_desc.bMaxPacketSize0);
        usb_dev_remove(dev_idx);
        return -1;
    }
    if (usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IN,
            USB_DESC_DEVICE, 0, 0, &dev_desc, sizeof(dev_desc)) < (int)sizeof(dev_desc)) {
        slog("usbhostd: enumerate get_device_desc_failed root=%d\n", root_port);
        usb_dev_remove(dev_idx);
        return -1;
    }
    slog("usbhostd: dev=%d root=%d vid=%04x pid=%04x class=%02x speed=%d depth=%u\n",
            dev_idx, root_port, dev_desc.idVendor, dev_desc.idProduct,
            dev_desc.bDeviceClass, speed, depth);

    if (usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IN,
            USB_DESC_CONFIG, 0, 0, cfg_head, sizeof(cfg_head)) < (int)sizeof(cfg_head)) {
        slog("usbhostd: enumerate get_config_head_failed\n");
        usb_dev_remove(dev_idx);
        return -1;
    }
    total_len = le16(cfg_head + 2);
    /* UVC cameras enumerate many alternate settings and routinely exceed
       1KB of configuration descriptor; the control bounce buffer holds
       up to 4KB. */
    if (total_len < sizeof(usb_config_desc_t) || total_len > 4096) {
        slog("usbhostd: enumerate invalid_config_len total=%u\n", total_len);
        usb_dev_remove(dev_idx);
        return -1;
    }

    cfg_buf = (uint8_t*)malloc(total_len);
    if (cfg_buf == NULL) {
        usb_dev_remove(dev_idx);
        return -1;
    }
    if (usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IN,
            USB_DESC_CONFIG, 0, 0, cfg_buf, total_len) < total_len) {
        slog("usbhostd: enumerate get_config_failed total=%u\n", total_len);
        free(cfg_buf);
        usb_dev_remove(dev_idx);
        return -1;
    }

    if (dev_desc.bDeviceClass == USB_CLASS_HUB) {
        free(cfg_buf);
        if (depth >= USB_MAX_HUB_DEPTH) {
            slog("usbhostd: hub too deep depth=%u\n", depth);
            usb_dev_remove(dev_idx);
            return 0;
        }
        if (usb_set_configuration(dev->hdev, ((usb_config_desc_t*)cfg_head)->bConfigurationValue) < 0) {
            slog("usbhostd: hub set_config_failed\n");
            usb_dev_remove(dev_idx);
            return -1;
        }
        return usb_enumerate_hub(dev_idx);
    }

    if (usb_set_configuration(dev->hdev, ((usb_config_desc_t*)cfg_buf)->bConfigurationValue) < 0) {
        slog("usbhostd: enumerate set_config_failed\n");
        free(cfg_buf);
        usb_dev_remove(dev_idx);
        return -1;
    }

    /* give the bsp layer a chance to claim a bulk-only mass-storage
       interface before the HID walk (platforms without bulk support
       return -1 and the device falls through to HID/unsupported) */
    bool mtp_claimed = usb_mtp_claim(dev->hdev, cfg_buf, total_len);
    if (mtp_claimed) {
        slog("usbhostd: mtp claimed dev=%d\n", dev_idx);
        registered++;
    }
    if (!mtp_claimed && usb_config_has_msc(cfg_buf, total_len)) {
        if (bsp_usb_msc_probe(dev->hdev, cfg_buf, total_len) == 0) {
            slog("usbhostd: msc claimed dev=%d\n", dev_idx);
            registered++;
        }
        else {
            msc_probe_failed = true;
            slog("usbhostd: msc probe failed dev=%d, retrying port\n", dev_idx);
        }
    }

    /* same claim slot for a bluetooth HCI interface (Intel combo cards):
       the bsp runs the whole firmware setup here and serves the H4
       stream to btd over dev_cntl (USBHCI_CMD_*) */
    if (bsp_usb_bt_probe(dev->hdev, dev_desc.idVendor, dev_desc.idProduct,
            cfg_buf, total_len) == 0) {
        slog("usbhostd: bt claimed dev=%d\n", dev_idx);
        registered++;
    }

    /* UVC webcam claim (platforms with isochronous support only): parses
       the format/frame/alt-setting descriptors and parks the selection;
       streaming itself starts on USB_UVC_CMD_START from the preview app */
    if (bsp_usb_uvc_probe != NULL &&
            bsp_usb_uvc_probe(dev->hdev, cfg_buf, total_len) == 0) {
        slog("usbhostd: uvc claimed dev=%d\n", dev_idx);
        registered++;
    }

    /* CDC Ethernet (ECM) network claim (platforms with bulk support only):
       the bsp selects the data alt-setting and serves frames to a board
       net driver over dev_cntl (USBNET_CMD_*) */
    if (bsp_usb_net_probe != NULL &&
            bsp_usb_net_probe(dev->hdev, cfg_buf, total_len) == 0) {
        slog("usbhostd: usb net claimed dev=%d\n", dev_idx);
        registered++;
    }

    memset(candidates, 0, sizeof(candidates));
    cand_count = usb_parse_candidates(cfg_buf, total_len, candidates, USB_MAX_CANDIDATES);
    slog("usbhostd: hid candidates dev=%d count=%d\n", dev_idx, cand_count);
    free(cfg_buf);

    for (int i = 0; i < cand_count; ++i) {
        uint8_t* report_desc = NULL;
        bool desc_ok = false;
        bool mouse_desc_ok = false;
        bool touch_desc_ok = false;
        bool touchpad_desc_ok = false;
        bool joy_desc_ok = false;
        uint8_t kbd_id = 0, mouse_id = 0;
        uint8_t probe_kbd_id = 0, probe_mouse_id = 0;
        bool composite_ok = false;
        hid_dev_type_t dev_type = HID_DEV_TYPE_UNKNOWN;
        mouse_parser_t mouse_probe;
        touch_parser_t touch_probe;
        touch_mt_parser_t touch_mt_probe;
        touchpad_parser_t touchpad_probe;
        joystick_parser_t joy_probe;
        bool touch_mt_desc_ok = false;

        if (!candidates[i].valid) {
            continue;
        }
        slog("usbhostd: hid candidate dev=%d iface=%u subclass=%u protocol=%u ep=%02x mps=%u interval=%u report_len=%u\n",
                dev_idx, candidates[i].iface_num, candidates[i].subclass,
                candidates[i].protocol, candidates[i].ep_addr,
                candidates[i].max_packet, candidates[i].interval,
                candidates[i].report_desc_len);
        if (candidates[i].report_desc_len > 0 && candidates[i].report_desc_len <= 1024) {
            report_desc = (uint8_t*)malloc(candidates[i].report_desc_len);
            if (report_desc != NULL &&
                    usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IFACE_IN,
                        USB_DESC_HID_REPORT, 0, candidates[i].iface_num, report_desc,
                        candidates[i].report_desc_len) >= candidates[i].report_desc_len) {
                desc_ok = true;
            }
        }
        if (desc_ok) {
            mouse_desc_ok = hid_probe_mouse_report(report_desc,
                    candidates[i].report_desc_len, &mouse_probe);
            touch_desc_ok = hid_probe_touch_report(report_desc,
                    candidates[i].report_desc_len, &touch_probe);
            touch_mt_desc_ok = hid_probe_touch_mt_report(report_desc,
                    candidates[i].report_desc_len, &touch_mt_probe);
            touchpad_desc_ok = hid_probe_touchpad_report(report_desc,
                    candidates[i].report_desc_len, &touchpad_probe);
            joy_desc_ok = hid_probe_joystick_report(report_desc,
                    candidates[i].report_desc_len, &joy_probe);
            dev_type = hid_detect_device_type(report_desc, candidates[i].report_desc_len);
            if (!mouse_desc_ok && !touch_desc_ok && !touchpad_desc_ok && !joy_desc_ok &&
                    dev_type == HID_DEV_TYPE_UNKNOWN) {
                /* nothing recognized: the control read may have returned
                   garbled data of the right length -- refetch once */
                if (usb_get_descriptor(dev->hdev, USB_REQTYPE_STD_IFACE_IN,
                        USB_DESC_HID_REPORT, 0, candidates[i].iface_num, report_desc,
                        candidates[i].report_desc_len) >= candidates[i].report_desc_len) {
                    mouse_desc_ok = hid_probe_mouse_report(report_desc,
                            candidates[i].report_desc_len, &mouse_probe);
                    touch_desc_ok = hid_probe_touch_report(report_desc,
                            candidates[i].report_desc_len, &touch_probe);
                    touch_mt_desc_ok = hid_probe_touch_mt_report(report_desc,
                            candidates[i].report_desc_len, &touch_mt_probe);
                    touchpad_desc_ok = hid_probe_touchpad_report(report_desc,
                            candidates[i].report_desc_len, &touchpad_probe);
                    joy_desc_ok = hid_probe_joystick_report(report_desc,
                            candidates[i].report_desc_len, &joy_probe);
                    dev_type = hid_detect_device_type(report_desc, candidates[i].report_desc_len);
                }
            }
            if (mouse_desc_ok && dev_type == HID_DEV_TYPE_UNKNOWN) {
                dev_type = HID_DEV_TYPE_MOUSE;
            }
            if (joy_desc_ok && dev_type == HID_DEV_TYPE_UNKNOWN) {
                dev_type = HID_DEV_TYPE_JOYSTICK;
            }
            /* a PTP descriptor also satisfies the single-contact touch
               parser (it sees contact 0's tip/x/y), so the multi-contact
               touchpad result must win the type decision */
            if (touchpad_desc_ok) {
                dev_type = HID_DEV_TYPE_TOUCHPAD;
            }
            else if (touch_desc_ok) {
                dev_type = HID_DEV_TYPE_TOUCH;
            }
            composite_ok = hid_parse_report_ids(report_desc,
                    candidates[i].report_desc_len, &probe_kbd_id,
                    &probe_mouse_id) == 0;
        }
        slog("usbhostd: hid probe dev=%d iface=%u desc=%d type=%d mouse=%d touch=%d touchpad=%d joy=%d kbd_rid=%u mouse_rid=%u\n",
                dev_idx, candidates[i].iface_num, desc_ok ? 1 : 0,
                dev_type, mouse_desc_ok ? 1 : 0, touch_desc_ok ? 1 : 0,
                touchpad_desc_ok ? 1 : 0, joy_desc_ok ? 1 : 0,
                desc_ok ? hid_find_kbd_report_id(report_desc,
                        candidates[i].report_desc_len) : 0,
                composite_ok ? probe_mouse_id : 0);

        /* composite: boot-keyboard interface whose report descriptor
           actually multiplexes kbd+mouse via report IDs */
        if (desc_ok && hid_parse_report_ids(report_desc,
                candidates[i].report_desc_len, &kbd_id, &mouse_id) == 0) {
            if (usb_register_composite(dev_idx, &candidates[i], kbd_id, mouse_id,
                    mouse_desc_ok ? &mouse_probe : NULL,
                    joy_desc_ok ? &joy_probe : NULL) == 0) {
                registered++;
            }
        }
        else if (dev_type == HID_DEV_TYPE_TOUCHPAD && touchpad_desc_ok) {
            if (usb_register_touchpad(dev_idx, &candidates[i], &touchpad_probe) == 0) {
                registered++;
            }
        }
        else if (dev_type == HID_DEV_TYPE_TOUCH && (touch_desc_ok || touch_mt_desc_ok)) {
            if (usb_register_touch(dev_idx, &candidates[i], &touch_probe,
                    &touch_mt_probe) == 0) {
                registered++;
            }
        }
        else if (dev_type == HID_DEV_TYPE_JOYSTICK && joy_desc_ok) {
            if (usb_register_joystick(dev_idx, &candidates[i], &joy_probe) == 0) {
                registered++;
            }
        }
        else if (dev_type == HID_DEV_TYPE_KEYBOARD ||
                (candidates[i].subclass == USB_SUBCLASS_BOOT &&
                 candidates[i].protocol == USB_PROTOCOL_KEYBOARD)) {
            /* a keyboard collection may multiplex extra reports (e.g.
               consumer/media) on the same endpoint via report IDs even
               without a mouse collection; plain boot layouts have ID 0 */
            uint8_t kbd_rid = desc_ok ?
                    hid_find_kbd_report_id(report_desc,
                            candidates[i].report_desc_len) : 0;
            if (usb_register_keyboard(dev_idx, &candidates[i], kbd_rid) == 0) {
                registered++;
            }
        }
        else if (dev_type == HID_DEV_TYPE_MOUSE ||
                (candidates[i].subclass == USB_SUBCLASS_BOOT &&
                 candidates[i].protocol == USB_PROTOCOL_MOUSE)) {
            if (usb_register_mouse(dev_idx, &candidates[i],
                    mouse_desc_ok ? &mouse_probe : NULL) == 0) {
                registered++;
            }
        }
        else {
            /* unknown HID type, skip */
        }

        if (report_desc != NULL) {
            free(report_desc);
        }
    }

    if (msc_probe_failed && registered == 0) {
        /* Do not park a failed MSC as an unsupported device.  That prevents
         * the next root-port scan from retrying a Type-C disk whose media was
         * not ready during its first descriptor pass. */
        usb_dev_remove(dev_idx);
        return -1;
    }
    if (registered == 0) {
        /*
         * Nothing we can drive on it. Keep the slot: it stays addressed
         * and configured, so it is quiet on the bus and — more
         * importantly — the scan paths see have_dev and stop re-running
         * the whole descriptor walk once a second for every mass-storage
         * stick or printer plugged in. The slot is released for real when
         * the port reports a disconnect.
         */
        dev->unsupported = true;
        slog("usbhostd: dev=%d no claimed HID/MSC interface\n", dev_idx);
        return 0;
    }
    return registered;
}

static bool usb_poll_inputs(vdevice_t* dev);

/* Drain HID reports without touching usb_lock. Registered as the BSP
 * wait hook so the BSP-level command/transfer/reset timeouts (up to 1s
 * each, not covered by usb_attach_wait) keep dispatching input while a
 * dead device sits out its attach on this same thread. Unlike
 * usb_msc_yield() this must NOT drop the lock: it runs inside usb_step's
 * own lock scope, and unlocking would let an IPC worker enter the BSP
 * mid-command. _host_dev is NULL during the boot-time first scan. */
static void usb_wait_drain(void) {
    if (_host_dev == NULL)
        return;
    bsp_usb_poll();
    if (usb_poll_inputs(_host_dev))
        _next_reassert_ms = kernel_tic_ms(0) + USB_WAKE_REASSERT_MS;
}

/* Sleep in small steps while draining HID reports. Hub bring-up runs on the
 * same thread that dispatches input (usb_step), so a bare usleep() here
 * freezes the mouse for the whole window -- the same failure class as the
 * SPMI prescan stall that moved to usb_prescan_thread(). Mirrors the drain
 * in usb_msc_yield(); _host_dev is NULL during the boot-time first scan. */
static void usb_attach_wait(uint32_t ms) {
    uint64_t deadline = kernel_tic_ms(0) + ms;
    for (;;) {
        uint64_t now = kernel_tic_ms(0);
        if (now >= deadline)
            break;
        uint32_t step = (uint32_t)(deadline - now);
        if (step > 10u)
            step = 10u;
        usleep(step * 1000u);
        usb_wait_drain();
    }
}

/* reset one hub port and enumerate whatever shows up behind it */
static int usb_hub_attach_port(int dev_idx, uint8_t port) {
    usb_dev_t* dev = &_devs[dev_idx];
    uint16_t status = 0, change = 0;
    int speed;
    bool enabled = false;
    int ret;

    for (int attempt = 1; attempt <= 3; ++attempt) {
        if (usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_PORT_RESET, true) < 0) {
            slog("usbhostd: hub dev=%d port=%u reset_req_failed\n", dev_idx, port);
            return -1;
        }
        for (int waited = 0; waited < 50; ++waited) {
            usb_attach_wait(10);
            if (usb_hub_port_status(dev->hdev, port, &status, &change) != 0) {
                return -1;
            }
            if ((status & USB_HUB_PS_RESET) == 0 &&
                    (status & USB_HUB_PS_ENABLE) != 0 &&
                    (status & USB_HUB_PS_CONNECTION) != 0) {
                enabled = true;
                break;
            }
        }
        if (enabled) {
            break;
        }
        usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_C_PORT_RESET, false);
        usb_attach_wait(50);
    }
    if (!enabled) {
        slog("usbhostd: hub dev=%d port=%u reset_failed status=%04x\n",
                dev_idx, port, status);
        return -1;
    }
    /* TRSTRCY recovery: SuperSpeed link training / device state settle
     * before the first control transfer (Linux waits ~50ms here). */
    usb_attach_wait(50);

    if (dev->speed >= BSP_USB_SPEED_SUPER) {
        /* SS/SS+ hub downstream port status carries the link rate in bits
         * 12:10 (0 = 5 Gbps, 1 = 10 Gbps). */
        uint16_t ss_speed = status & USB_SS_HUB_PS_SPEED_MASK;
        speed = (ss_speed == USB_SS_HUB_PS_SPEED_10GBPS) ?
                BSP_USB_SPEED_SUPER_PLUS : BSP_USB_SPEED_SUPER;
    }
    else if (status & USB_HUB_PS_LOW_SPEED)
        speed = BSP_USB_SPEED_LOW;
    else if (status & USB_HUB_PS_HIGH_SPEED)
        speed = BSP_USB_SPEED_HIGH;
    else
        speed = BSP_USB_SPEED_FULL;
    ret = usb_enumerate_device(dev->root_port, speed, dev_idx, port);
    usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_C_PORT_RESET, false);
    return ret;
}

static void usb_hub_park(usb_dev_t* dev, uint8_t port) {
    /* permanently failing device: park the port so the reset/address
       cycle stops stalling HID dispatch; only a genuine replug (sustained
       absence >= USB_HUB_REPLUG_ABSENT_SCANS, then reconnect) re-arms it */
    if (dev->port_retry_ms[port] != (uint64_t)-1) {
        slog("usbhostd: hub dev=%d port=%u failed %u attaches, parked until replug\n",
                (int)(dev - _devs), port, dev->port_fail_streak[port]);
    }
    dev->port_retry_ms[port] = (uint64_t)-1;
}

static void usb_hub_retry_fail(usb_dev_t* dev, uint8_t port, uint64_t now) {
    if (port > 8)
        return;
    if (dev->port_fail_streak[port] == 0)
        dev->port_fail_first_ms[port] = now;
    if (dev->port_fail_streak[port] < 0xffu)
        dev->port_fail_streak[port]++;
    if (dev->port_fail_streak[port] >= USB_HUB_ATTACH_FAIL_MAX ||
            now - dev->port_fail_first_ms[port] >= USB_HUB_ATTACH_FAIL_WINDOW_MS) {
        usb_hub_park(dev, port);
        return;
    }
    uint32_t d = dev->port_retry_delay_ms[port];
    if (d < USB_HUB_RETRY_INTERVAL_MS)
        d = USB_HUB_RETRY_INTERVAL_MS;
    dev->port_retry_ms[port] = now + d;
    d *= 2u;
    if (d > USB_HUB_RETRY_MAX_MS)
        d = USB_HUB_RETRY_MAX_MS;
    dev->port_retry_delay_ms[port] = d;
}

static void usb_hub_retry_ok(usb_dev_t* dev, uint8_t port) {
    if (port > 8)
        return;
    dev->port_retry_ms[port] = 0;
    dev->port_retry_delay_ms[port] = 0;
    dev->port_fail_streak[port] = 0;
    dev->port_fail_first_ms[port] = 0;
}

/* retry gate for a failing hub port: parked ports never retry, and a
   streak that has run out its wall-clock window is parked here before
   another attempt starts (an in-flight attempt may still finish, but no
   new reset/address cycle begins after the window) */
static bool usb_hub_retry_due(usb_dev_t* dev, uint8_t port, uint64_t now) {
    if (dev->port_retry_ms[port] == (uint64_t)-1)
        return false;
    if (dev->port_fail_streak[port] > 0 &&
            now - dev->port_fail_first_ms[port] >= USB_HUB_ATTACH_FAIL_WINDOW_MS) {
        usb_hub_park(dev, port);
        return false;
    }
    return now >= dev->port_retry_ms[port];
}

static int usb_enumerate_hub(int dev_idx) {
    usb_dev_t* dev = &_devs[dev_idx];
    usb_setup_pkt_t setup;
    uint8_t hub_desc[12];
    uint8_t num_ports;
    int registered = 0;

    memset(&setup, 0, sizeof(setup));
    setup.bmRequestType = USB_REQTYPE_CLASS_DEV_IN;
    setup.bRequest = USB_REQ_GET_DESCRIPTOR;
    setup.wValue = (uint16_t)((dev->speed >= BSP_USB_SPEED_SUPER ?
            USB_DESC_SS_HUB : USB_DESC_HUB) << 8);
    setup.wLength = sizeof(hub_desc);
    /* USB2 hubs return a 9-byte short descriptor, SuperSpeed hubs 12. */
    if (bsp_usb_control_xfer(dev->hdev, &setup, hub_desc, true) < 9) {
        slog("usbhostd: hub dev=%d get_hub_desc_failed\n", dev_idx);
        usb_dev_remove(dev_idx);
        return -1;
    }
    num_ports = hub_desc[2];
    if (num_ports > 8) {
        num_ports = 8;
    }
    dev->is_hub = true;
    dev->hub_ports = num_ports;
    slog("usbhostd: hub dev=%d ports=%u depth=%u\n", dev_idx, num_ports, dev->depth);

    /* SuperSpeed hubs use the Hub Depth as the offset into the route
       string to locate their downstream port nibble.  Without it the hub
       cannot route packets from children and xHCI Address Device fails
       with a transaction error. */
    if (dev->speed >= BSP_USB_SPEED_SUPER) {
        memset(&setup, 0, sizeof(setup));
        setup.bmRequestType = USB_REQTYPE_CLASS_DEV_OUT;
        setup.bRequest = USB_REQ_SET_HUB_DEPTH;
        setup.wValue = (uint16_t)dev->depth;
        if (bsp_usb_control_xfer(dev->hdev, &setup, NULL, false) < 0) {
            slog("usbhostd: hub dev=%d set_hub_depth_failed\n", dev_idx);
            usb_dev_remove(dev_idx);
            return -1;
        }
    }

    /* the controller may need to know about the hub before children attach */
    if (bsp_usb_device_configure_hub(dev->hdev, num_ports) != 0) {
        slog("usbhostd: hub dev=%d configure_hub_failed\n", dev_idx);
        usb_dev_remove(dev_idx);
        return -1;
    }

    for (uint8_t port = 1; port <= num_ports; ++port) {
        usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_PORT_POWER, true);
    }
    /* bPwrOn2PwrGood is in 2ms units; add margin for slow rails. The hub
       only reports stable connection status once downstream VBUS has
       ramped, so actually waiting here is what lets the first scan pass
       find the devices */
    uint32_t pwr_ms = (uint32_t)hub_desc[5] * 2u + 100u;
    if (pwr_ms > USB_HUB_PWR_WAIT_MAX_MS) {
        pwr_ms = USB_HUB_PWR_WAIT_MAX_MS;
    }
    usb_attach_wait(pwr_ms);

    /* Scan ports until every port is handled, with a bounded grace window
       for devices that debounce slowly after power-good: a device missed
       here has its connection change bit consumed below, so without the
       grace window it would only resurface on a later scan tick */
    uint32_t handled = 0;
    uint64_t grace_deadline = kernel_tic_ms(0) + USB_HUB_CONNECT_GRACE_MS;
    for (;;) {
        bool all_done = true;

        for (uint8_t port = 1; port <= num_ports; ++port) {
            uint16_t status = 0, change = 0;
            int ret;

            if ((handled & (1u << port)) != 0) {
                continue;
            }
            if (usb_hub_port_status(dev->hdev, port, &status, &change) != 0) {
                handled |= (1u << port);
                continue;
            }
            if (change & USB_HUB_PC_CONNECTION) {
                usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_C_PORT_CONNECTION, false);
            }
            if ((status & USB_HUB_PS_CONNECTION) == 0) {
                all_done = false;
                continue;
            }
            handled |= (1u << port);
            ret = usb_hub_attach_port(dev_idx, port);
            if (ret > 0) {
                registered += ret;
            }
            else {
                /* bring-up failed: pace the recovery retries in usb_hub_scan */
                usb_hub_retry_fail(dev, port, kernel_tic_ms(0));
            }
        }
        if (all_done || kernel_tic_ms(0) >= grace_deadline) {
            break;
        }
        usb_attach_wait(20);
    }
    /* the hub device itself stays registered even with no children yet:
       the periodic scan keeps watching its ports */
    return registered;
}

static void usb_enum_failed(void);

static bool hub_port_has_child(int dev_idx, uint8_t port) {
    for (int i = 0; i < USB_MAX_DEVS; ++i) {
        if (_devs[i].present && _devs[i].parent == dev_idx &&
                _devs[i].parent_port == port) {
            return true;
        }
    }
    return false;
}

/* poll a live hub for connect/disconnect changes on its ports */
static void usb_hub_scan(int dev_idx) {
    usb_dev_t* dev = &_devs[dev_idx];
    uint64_t now = kernel_tic_ms(0);
    int probed = 0;

    for (uint8_t port = 1; port <= dev->hub_ports; ++port) {
        uint16_t status = 0, change = 0;

        if (usb_hub_port_status(dev->hdev, port, &status, &change) != 0) {
            continue;
        }
        probed++;
        /* track connection presence across scans. A failed attach can itself
           raise C_PORT_CONNECTION while presence never changed -- that must
           not re-arm a parked port. Reconnect after a SHORT absence (>= 2
           scans, i.e. the flaky device dropping 2-3s during our own reset
           and popping back) only re-opens the retry gate: the failure streak
           and the 10s window start survive, so a dead port still parks within
           the window no matter how often it flaps. Only a sustained absence
           (>= USB_HUB_REPLUG_ABSENT_SCANS, ~10s -- a real unplug/replug) fully
           re-arms and unparks; a parked port ignores short flaps entirely. */
        {
            bool conn = (status & USB_HUB_PS_CONNECTION) != 0;
            uint16_t bit = (uint16_t)(1u << port);
            if (conn) {
                if (!(dev->port_conn_seen & bit) &&
                        dev->port_disc_scans[port] >= 2) {
                    if (dev->port_disc_scans[port] >= USB_HUB_REPLUG_ABSENT_SCANS) {
                        usb_hub_retry_ok(dev, port);
                    }
                    else if (dev->port_retry_ms[port] != (uint64_t)-1) {
                        dev->port_retry_ms[port] = 0;
                        dev->port_retry_delay_ms[port] = 0;
                    }
                }
                dev->port_disc_scans[port] = 0;
                dev->port_conn_seen = (uint16_t)(dev->port_conn_seen | bit);
            }
            else {
                if (dev->port_disc_scans[port] < 0xffu)
                    dev->port_disc_scans[port]++;
                dev->port_conn_seen = (uint16_t)(dev->port_conn_seen & (uint16_t)~bit);
            }
        }
        if ((change & USB_HUB_PC_CONNECTION) != 0) {
            usb_hub_port_feature(dev->hdev, port, USB_HUB_FEAT_C_PORT_CONNECTION, false);

            /* drop whatever was on this port */
            for (int i = 0; i < USB_MAX_DEVS; ++i) {
                if (_devs[i].present && _devs[i].parent == dev_idx &&
                        _devs[i].parent_port == port) {
                    slog("usbhostd: hub dev=%d port=%u disconnected\n", dev_idx, port);
                    usb_dev_remove_tree(i);
                }
            }
            if (status & USB_HUB_PS_CONNECTION) {
                /* a failed attach can itself set C_PORT_CONNECTION again;
                   keep the same exponential backoff instead of treating
                   that as a fresh hotplug and re-enumerating in a loop */
                if (usb_hub_retry_due(dev, port, now)) {
                    if (usb_hub_attach_port(dev_idx, port) <= 0) {
                        usb_hub_retry_fail(dev, port, now);
                    }
                    else {
                        usb_hub_retry_ok(dev, port);
                    }
                }
            }
            /* no connection: do NOT clear retry/park state here. A flaky
               device drops for a moment during our own reset and latches
               C_PORT_CONNECTION; clearing the failure streak on that event
               let a dead port retry forever. Re-arm is owned by the presence
               tracking above: short flaps only re-open the retry gate, only
               a sustained absence (~10s, a real replug) unparks. */
            continue;
        }
        /* a connected port with no child failed its bring-up earlier (its
           connection change bit was already consumed during enumeration):
           keep retrying at a paced interval instead of leaving the device
           dead until a physical replug, until the failure streak parks the
           port for good (usb_hub_retry_fail) */
        if ((status & USB_HUB_PS_CONNECTION) != 0 &&
                !hub_port_has_child(dev_idx, port) &&
                usb_hub_retry_due(dev, port, now)) {
            if (usb_hub_attach_port(dev_idx, port) > 0) {
                usb_hub_retry_ok(dev, port);
            }
            else {
                usb_hub_retry_fail(dev, port, now);
            }
        }
    }

    /*
     * Not one port status came back. That is what a controller re-init looks
     * like from up here: the bsp layer forgot every address it had handed
     * out, so this hub's handle is dead and no amount of per-port retrying
     * can revive it -- the port never even reports a connection change, so
     * nothing else in the tree walk notices either. Drop the tree and let
     * the next scan re-walk it from the root.
     *
     * This is also what makes a link-speed downgrade the bsp layer latched
     * take effect: raspix forces FS/LS-only when an FS/LS device turns up
     * behind a high-speed hub, the one topology a DWC2 without split
     * transactions cannot serve, and it does that from inside the failed
     * attach of the hub's child. Without this escalation the dead hub is
     * polled forever, the keyboard behind it never appears, and the only
     * symptom is silence.
     */
    if (probed == 0 && dev->hub_ports > 0) {
        if (++dev->hub_dead_polls >= USB_HUB_DEAD_POLLS) {
            slog("usbhostd: hub dev=%d unreachable for %u scans, dropping the tree\n",
                    dev_idx, (uint32_t)USB_HUB_DEAD_POLLS);
            /* Only this hub's endpoint has failed.  Removing the complete
             * root-port tree would also discard an independent MSC device
             * on the same root port and can strand the selected rootfs. */
            usb_dev_remove_tree(dev_idx);
            usb_enum_failed();
            return;
        }
    }
    else {
        dev->hub_dead_polls = 0;
    }
}

/* check the bsp root ports for connect/disconnect */
static void usb_scan_root_ports(void) {
    static bool startup_logged;
    int port_count = bsp_usb_root_port_count();
    uint32_t changes = bsp_usb_root_port_changes();

    if (!startup_logged) {
        slog("usbhostd: startup root_ports=%d changes=%08x\n",
                port_count, changes);
        for (int p = 1; p <= port_count; ++p) {
            slog("usbhostd: startup root_port=%d connected=%d\n", p,
                    bsp_usb_root_port_connected(p) ? 1 : 0);
        }
        startup_logged = true;
    }

    for (int p = 1; p <= port_count; ++p) {
        bool connected = bsp_usb_root_port_connected(p);
        bool have_dev = false;

        for (int i = 0; i < USB_MAX_DEVS; ++i) {
            if (_devs[i].present && _devs[i].parent < 0 &&
                    _devs[i].root_port == p) {
                have_dev = true;
                break;
            }
        }

        if ((changes & (1u << (p - 1))) != 0 && have_dev && !connected) {
            slog("usbhostd: root port=%d disconnected\n", p);
            usb_root_remove(p);
            have_dev = false;
        }
        if (connected && !have_dev) {
            int speed = bsp_usb_root_port_reset(p);
            if (speed < 0) {
                slog("usbhostd: root port=%d reset_failed\n", p);
                usb_enum_failed();
                continue;
            }
            slog("usbhostd: root port=%d connected speed=%d\n", p, speed);
            if (usb_enumerate_device(p, speed, -1, 0) < 0) {
                slog("usbhostd: root port=%d enumerate_failed\n", p);
                usb_enum_failed();
            }
            else {
                slog("usbhostd: root port=%d enumerate_ok\n", p);
                _enum_fail_streak = 0;
            }
        }
    }
}

/*
 * Root-port bring-up failed this pass. Retry tighter than the normal scan
 * tick -- devices whose firmware needs a moment after power-up come back
 * fast -- backing off stepwise towards the scan interval. After a streak
 * of failures re-initialize the whole controller: some controllers latch a
 * wedged port state (reset succeeds, then no SETUP ever gets answered)
 * that only a bring-up from scratch clears.
 */
/*
 * Root-port bring-up failed this pass. Retry tighter than the normal scan
 * tick -- devices whose firmware needs a moment after power-up come back
 * fast -- backing off stepwise towards the scan interval. After a streak
 * of failures re-initialize the whole controller: some controllers latch a
 * wedged port state (reset succeeds, then no SETUP ever gets answered)
 * that only a bring-up from scratch clears.
 *
 * The escalation is GATED on having no registered inputs: bsp_usb_reinit()
 * resets the whole controller, destroying every device on it - including a
 * working keyboard/mouse. Real-machine evidence (USB3 stick on xHCI): its
 * failing enumeration escalated to a controller reset every few seconds,
 * killing and re-enumerating the mouse each cycle ("stutter"), until one
 * reset left the controller wedged and input died for good. A controller
 * with live HID traffic demonstrably works; a failing new device must
 * never cost the working ones more than a retry pause.
 */
static void usb_enum_failed(void) {
    uint64_t now = kernel_tic_ms(0);
    uint32_t retry_ms;
    bool have_inputs = false;

    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (_inputs[i].present) {
            have_inputs = true;
            break;
        }
    }

    _enum_fail_streak++;
    retry_ms = 200u + (_enum_fail_streak - 1u) * 100u;
    if (retry_ms > USB_SCAN_INTERVAL_MS) {
        retry_ms = USB_SCAN_INTERVAL_MS;
    }
    if (_enum_fail_streak >= USB_ENUM_FAIL_REINIT_AFTER && !have_inputs) {
        _enum_fail_streak = 0;
        if (bsp_usb_reinit() == 0) {
            slog("usbhostd: controller re-init after repeated enumeration failures\n");
            /* the controller forgot every device (all addresses and
               endpoints are gone): drop the policy tables too, stale bsp
               handles must never be polled -- the next scan re-enumerates
               the tree from scratch */
            memset(_devs, 0, sizeof(_devs));
            memset(_inputs, 0, sizeof(_inputs));
            retry_ms = 500u; /* let the controller settle */
        }
    }
    else if (_enum_fail_streak == USB_ENUM_FAIL_REINIT_AFTER && have_inputs) {
        slog("usbhostd: enum keeps failing but inputs are live, reinit skipped\n");
    }
    if (now + retry_ms < _next_scan_ms) {
        _next_scan_ms = now + retry_ms;
    }
}

/* ---------------- input polling / dispatch ---------------- */

/*
 * Mouse reports are incremental: unlike keyboard snapshots, a frame byte-
 * identical to the previous one can still carry fresh movement, so the
 * memcmp dedupe used for keyboards is wrong here. The only frame that
 * carries no information at all is "buttons unchanged AND zero movement
 * AND zero wheel". Devices that ignore Set_Idle resend exactly that frame
 * at up to 1000Hz (raspi5 honours the real 1ms bInterval), and without
 * this drop the whole dispatch/wake/drain chain runs flat-out forever on
 * an idle mouse.
 */
static bool mouse_payload_idle(usb_input_dev_t* in, const uint8_t* payload) {
    if (payload[0] != in->last_mouse_btn ||
            payload[1] != 0 || payload[2] != 0 || payload[3] != 0) {
        return false;
    }
    return true;
}

/* Normalize one raw gamepad report with the descriptor-driven parser and
   fan it out on the joystick report id as a js_evt_t (zero-padded to the
   fixed HID_JOYSTICK_RAW_SIZE stride, which is what hid_joystickd's USB-mode
   pass-through expects). Coalesces identical consecutive frames so an idle
   pad that ignores Set_Idle cannot spin the dispatch/wake chain. Returns
   true when a frame was dispatched. */
static bool usb_dispatch_joystick(usb_input_dev_t* in, const uint8_t* report,
        int ret, bool* any_edge) {
    uint8_t payload[HID_MAX_EVENT_SIZE];
    js_evt_t evt;

    if (joystick_normalize_report(&in->joystick, report, ret, &evt) != 0) {
        return false;
    }
    if (in->last_js_valid && memcmp(&in->last_js, &evt, sizeof(js_evt_t)) == 0) {
        return false;
    }
    in->last_js = evt;
    in->last_js_valid = true;
    memset(payload, 0, sizeof(payload));
    memcpy(payload, &evt, sizeof(js_evt_t));
    if (hid_dispatch_evt(HID_REPORT_ID_JOYSTICK, payload, HID_JOYSTICK_RAW_SIZE)) {
        *any_edge = true;
    }
    return true;
}

static bool usb_poll_inputs(vdevice_t* dev) {
    uint8_t report[HID_MAX_REPORT];
    uint8_t payload[HID_MAX_EVENT_SIZE];
    bool got = false;
    /* at least one subscriber queue went empty -> non-empty this pass */
    bool any_edge = false;

    /* subscribers are woken directly inside hid_dispatch_evt() on the
       empty -> non-empty edge of their own queue; no node broadcast here */
    hid_set_node(dev->mnt_info.node);

    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        usb_input_dev_t* in = &_inputs[i];
        int ret;

        if (!in->present) {
            continue;
        }
        memset(report, 0, sizeof(report));
        ret = bsp_usb_int_in_poll(_devs[in->dev_idx].hdev, in->ep_addr,
                report, sizeof(report));
        if (ret == -2) {
            /* STALL: clear the device-side halt (and let the bsp layer
               resync the controller) or it stalls again forever */
            slog("usbhostd: input slot=%d ep=%02x stalled, clearing halt\n",
                    i, in->ep_addr);
            (void)bsp_usb_ep_clear_halt(_devs[in->dev_idx].hdev, in->ep_addr);
            continue;
        }
        if (ret <= 0) {
            /* 0: no data yet; <0: transient error, the next call retries */
            if (ret < 0) {
                static uint32_t input_error_logs;
                if (input_error_logs < 16) {
                    slog("usbhostd: input poll error slot=%d type=%s dev=%d ep=%02x ret=%d\n",
                            i, hid_input_type_name(in->type), in->dev_idx,
                            in->ep_addr, ret);
                    input_error_logs++;
                }
            }
            /* touchpad silence fallback: a pad that stopped reporting while
               a contact was active never sent the lift frame -- synthesize
               one all-up frame so the gesture client releases. One-shot
               until a new contact arrives. */
            if (in->type == HID_INPUT_TOUCHPAD && in->tp_has_contact &&
                    !in->tp_silence_fired &&
                    kernel_tic_ms(0) - in->tp_last_activity_ms >= TP_SILENCE_MS) {
                touchpad_evt_t tp;
                uint8_t payload[HID_MAX_EVENT_SIZE];
                memset(&tp, 0, sizeof(tp));
                tp.x_max = in->touchpad.x_max > 0xFFFFu ?
                        (uint16_t)0xFFFFu : (uint16_t)in->touchpad.x_max;
                tp.y_max = in->touchpad.y_max > 0xFFFFu ?
                        (uint16_t)0xFFFFu : (uint16_t)in->touchpad.y_max;
                memset(payload, 0, sizeof(payload));
                memcpy(payload, &tp, sizeof(tp));
                if (hid_dispatch_evt(HID_REPORT_ID_TOUCHPAD, payload,
                        HID_TOUCHPAD_EVENT_SIZE)) {
                    any_edge = true;
                }
                got = true;
                in->tp_silence_fired = true;
            }
            continue;
        }

        if (in->type == HID_INPUT_KEYBOARD) {
            /* the endpoint may carry reports from other collections
               (consumer/media): keep only the keyboard collection's
               report ID */
            if (in->kbd_report_id != 0 &&
                    (ret < 2 || report[0] != in->kbd_report_id)) {
                continue;
            }
            if ((uint8_t)ret == in->last_len && memcmp(in->last_report, report, ret) == 0) {
                continue;
            }
            memcpy(in->last_report, report, ret);
            in->last_len = (uint8_t)ret;
            memset(payload, 0, sizeof(payload));
            if (in->kbd_report_id != 0) {
                /* strip the report ID: consumers expect the plain body */
                memcpy(payload, report + 1,
                        (ret - 1) > HID_KEYBOARD_EVENT_SIZE ?
                                HID_KEYBOARD_EVENT_SIZE : (ret - 1));
            }
            else {
                memcpy(payload, report,
                        ret > HID_KEYBOARD_EVENT_SIZE ? HID_KEYBOARD_EVENT_SIZE : ret);
            }
            if (hid_dispatch_evt(HID_REPORT_ID_KEYBOARD, payload, HID_KEYBOARD_EVENT_SIZE)) {
                any_edge = true;
            }
            got = true;
        }
        else if (in->type == HID_INPUT_MOUSE) {
            memset(payload, 0, sizeof(payload));
            if (mouse_normalize_report(&in->mouse, report, ret, payload) == HID_POINTER_EVENT_SIZE) {
                if (mouse_payload_idle(in, payload)) {
                    continue;
                }
                in->last_mouse_btn = payload[0];
            }
            else {
                memcpy(payload, report, ret > HID_POINTER_EVENT_SIZE ? HID_POINTER_EVENT_SIZE : ret);
            }
            if (hid_dispatch_evt(HID_REPORT_ID_MOUSE, payload, HID_POINTER_EVENT_SIZE)) {
                any_edge = true;
            }
            /*
             * Absolute-coordinate mouse (USB touchscreen presenting as
             * Generic Desktop/Mouse): also dispatch as touch so hid_touchd
             * receives events.  The heuristic (both axes > 8 bits) rejects
             * standard 8-bit boot mice and relative devices.
             */
            if (in->mouse.valid && mouse_parser_is_absolute(&in->mouse)) {
                usb_dispatch_mouse_touch(in, report, ret, &any_edge);
            }
            got = true;
        }
        else if (in->type == HID_INPUT_TOUCHPAD) {
            /* digitizer reports arrive as full packets: strip the leading
               report id when polling the endpoint, then filter on the
               parser's id (the endpoint also carries the pad's mouse report
               id 1, which must not reach the touchpad consumers) */
            if (in->touchpad.has_report_id &&
                    (ret < 2 || report[0] != in->touchpad.report_id)) {
                continue;
            }
            /* any touchpad report -- even a byte-identical one -- proves the
               pad is awake and (probably) still holding a contact, so it
               refreshes the silence clock */
            in->tp_last_activity_ms = kernel_tic_ms(0);
            /* the pad is a contact stream: identical reports are forwarded
               too, so the gesture client can tell "finger still down" from
               "silence" (its 100 ms stuck-release must not fire while a
               held finger keeps being reported). Per-frame cost is on the
               same order as the report rate. */
            {
                touchpad_evt_t tp;
                if (touchpad_normalize_report(&in->touchpad, report, ret, &tp) == 0) {
                    uint8_t payload[HID_MAX_EVENT_SIZE];
                    memset(payload, 0, sizeof(payload));
                    memcpy(payload, &tp, sizeof(tp));
                    if (hid_dispatch_evt(HID_REPORT_ID_TOUCHPAD, payload,
                            HID_TOUCHPAD_EVENT_SIZE)) {
                        any_edge = true;
                    }
                    got = true;
                    if (tp.contact_count > 0) {
                        in->tp_has_contact = true;
                        in->tp_silence_fired = false;
                    }
                    else {
                        in->tp_has_contact = false;
                    }
                }
                else {
                    /* normalize failed: log the first few so the user can
                       diagnose descriptor/report-length mismatches */
                    static int touchpad_norm_fails = 0;
                    if (touchpad_norm_fails < 5) {
                        touchpad_norm_fails++;
                        slog("usbhostd: touchpad normalize FAILED slot=%d len=%d expect=%u rid=%u has_rid=%d report[0]=%02x\n",
                                i, ret, in->touchpad.report_bytes,
                                in->touchpad.report_id,
                                in->touchpad.has_report_id,
                                ret > 0 ? report[0] : 0);
                    }
                }
            }
        }
        else if (in->type == HID_INPUT_TOUCH) {
            if ((uint8_t)ret == in->last_len && memcmp(in->last_report, report, ret) == 0) {
                continue;
            }
            memcpy(in->last_report, report, ret);
            in->last_len = (uint8_t)ret;
            /* every touch source dispatches the same multi-contact frame:
               the MT parser when the descriptor has one, otherwise the
               legacy single-contact event wrapped into a one-slot frame */
            bool ok = false;
            if (in->touch_mt.valid) {
                touch_mt_evt_t frame;
                if (touch_mt_normalize_report(&in->touch_mt, report, ret, &frame) == 0) {
                    memcpy(payload, &frame, sizeof(frame));
                    if (hid_dispatch_evt(HID_REPORT_ID_TOUCH, payload,
                            HID_TOUCH_EVENT_SIZE)) {
                        any_edge = true;
                    }
                    ok = true;
                }
            }
            else if (touch_normalize_report(&in->touch, in->report_len, report, ret, payload) ==
                    HID_POINTER_EVENT_SIZE) {
                uint8_t frame[HID_TOUCH_EVENT_SIZE];
                touch_wrap_legacy(payload, frame);
                if (hid_dispatch_evt(HID_REPORT_ID_TOUCH, frame,
                        HID_TOUCH_EVENT_SIZE)) {
                    any_edge = true;
                }
                ok = true;
            }
            if (ok) {
                got = true;
            }
            else {
                /* normalize failed: log the first few so the user can
                   diagnose descriptor/report-length mismatches */
                static int touch_norm_fails = 0;
                if (touch_norm_fails < 5) {
                    touch_norm_fails++;
                    slog("usbhostd: touch normalize FAILED slot=%d len=%d expect=%u rid=%u has_rid=%d report[0]=%02x\n",
                            i, ret, in->report_len, in->touch.report_id,
                            in->touch.has_report_id, ret > 0 ? report[0] : 0);
                }
            }
        }
        else if (in->type == HID_INPUT_JOYSTICK) {
            if (usb_dispatch_joystick(in, report, ret, &any_edge)) {
                got = true;
            }
        }
        else if (in->type == HID_INPUT_COMPOSITE) {
            /* first byte is the HID report ID; strip it and route */
            uint8_t rid = report[0];
            if (ret < 2) {
                continue;
            }
            if (rid == in->kbd_report_id) {
                if ((uint8_t)ret == in->last_len && memcmp(in->last_report, report, ret) == 0) {
                    continue;
                }
                memcpy(in->last_report, report, ret);
                in->last_len = (uint8_t)ret;
                memset(payload, 0, sizeof(payload));
                memcpy(payload, report + 1,
                        (ret - 1) > HID_KEYBOARD_EVENT_SIZE ? HID_KEYBOARD_EVENT_SIZE : (ret - 1));
                if (hid_dispatch_evt(HID_REPORT_ID_KEYBOARD, payload, HID_KEYBOARD_EVENT_SIZE)) {
                    any_edge = true;
                }
                got = true;
            }
            else if (rid == in->mouse_report_id) {
                memset(payload, 0, sizeof(payload));
                if (mouse_normalize_report(&in->mouse, report, ret, payload) == HID_POINTER_EVENT_SIZE) {
                    if (mouse_payload_idle(in, payload)) {
                        if (in->mouse.valid && mouse_parser_is_absolute(&in->mouse)) {
                            usb_dispatch_mouse_touch(in, report, ret, &any_edge);
                        }
                        continue;
                    }
                    in->last_mouse_btn = payload[0];
                }
                else {
                    memcpy(payload, report + 1,
                            (ret - 1) > HID_POINTER_EVENT_SIZE ? HID_POINTER_EVENT_SIZE : (ret - 1));
                }
                if (hid_dispatch_evt(HID_REPORT_ID_MOUSE, payload, HID_POINTER_EVENT_SIZE)) {
                    any_edge = true;
                }
                if (in->mouse.valid && mouse_parser_is_absolute(&in->mouse)) {
                    usb_dispatch_mouse_touch(in, report, ret, &any_edge);
                }
                got = true;
            }
            else if (in->joystick_report_id != 0 && rid == in->joystick_report_id) {
                /* the uConsole-style composite keyboard also carries a
                   joystick/gamepad collection behind its own report id */
                if (usb_dispatch_joystick(in, report, ret, &any_edge)) {
                    got = true;
                }
            }
            /* any other report id (consumer/media etc.): no consumer, drop */
        }
    }

    /*
     * The edge wakes already fired inside hid_dispatch_evt(), directed
     * at each subscriber's own proc. Arm the backlog re-assert in case an
     * edge was spent on a consumer's generic token-0 IPC wait before it
     * reached its node block (see hid_backlog): while a queue stays
     * undrained, usb_step re-fires the directed wakes at a bounded rate.
     */
    if (any_edge) {
        _next_reassert_ms = kernel_tic_ms(0) + USB_WAKE_REASSERT_MS;
    }
    return got;
}

/* Called from the MSC worker between 16KB bulk chunks while usb_lock is
 * held.  Drain/re-arm HID endpoints and wake their consumers, then yield the
 * lock so the consumer read callbacks (and usb_step) can run during long
 * mass-storage transfers. */
static void usb_msc_yield(void) {
    if (_host_dev == NULL)
        return;
    bool any = false;
    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (_inputs[i].present) {
            any = true;
            break;
        }
    }
    if (!any)
        return;
    bsp_usb_poll();
    if (usb_poll_inputs(_host_dev))
        _next_reassert_ms = kernel_tic_ms(0) + USB_WAKE_REASSERT_MS;
    usb_unlock();
    syscall0(SYS_YIELD);
    usb_lock();
}

/* ---------------- main loop ---------------- */

static int __usb_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* out, void* p);
static int usb_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* out, void* p) {
    pthread_mutex_lock(&_devcntl_m);
    usb_lock();
    int r = __usb_dev_cntl(dev, from_pid, cmd, in, out, p);
    usb_unlock();
    pthread_mutex_unlock(&_devcntl_m);
    return r;
}
static int __usb_dev_cntl(vdevice_t* dev, int from_pid, int cmd,
        proto_t* in, proto_t* out, void* p) {
    (void)p;
    if (cmd >= USBHCI_CMD_INFO && cmd <= USBHCI_CMD_SETUP) {
        return bsp_usb_bt_cntl(dev, from_pid, cmd, in, out);
    }
    if (cmd >= USB_UVC_CMD_INFO && cmd <= USB_UVC_CMD_STATS) {
        if (bsp_usb_uvc_cntl != NULL)
            return bsp_usb_uvc_cntl(dev, from_pid, cmd, in, out);
        return -1;
    }
    if (cmd >= MTP_CMD_INFO && cmd <= MTP_CMD_SEND_END)
        return mtp_dev_cntl(dev, from_pid, cmd, in, out);
    if (cmd >= USBNET_CMD_INFO && cmd <= USBNET_CMD_TX) {
        if (bsp_usb_net_cntl != NULL)
            return bsp_usb_net_cntl(dev, from_pid, cmd, in, out);
        return -1;
    }
    return bsp_usb_msc_cntl(dev, from_pid, cmd, in, out);
}

static int usb_step(vdevice_t* dev, void* p) {
    uint64_t now = kernel_tic_ms(0);
    bool have_inputs = false;
    bool got;
    (void)p;

    /* PD/SPMI port management runs on usb_prescan_thread(), off this poll
       thread: its ~140ms SPMI probe used to sit ahead of usb_poll_inputs()
       here and stalled HID dispatch for that whole window once per scan tick
       (a periodic ~1s mouse stutter). */
    bool do_scan = (now >= _next_scan_ms);

    usb_lock();
    if (do_scan) {
        _next_scan_ms = now + (_usb_sleeping ?
            USB_SLEEP_SCAN_INTERVAL_MS : USB_SCAN_INTERVAL_MS);
        usb_scan_root_ports();
        for (int i = 0; i < USB_MAX_DEVS; ++i) {
            if (_devs[i].present && _devs[i].is_hub) {
                usb_hub_scan(i);
            }
        }
    }

    bsp_usb_poll();
    got = usb_poll_inputs(dev);
    /* isochronous video capture: drain completed isoc TDs and assemble
       UVC frames (no-op on platforms without the hook / no camera) */
    if (bsp_usb_uvc_poll != NULL)
        bsp_usb_uvc_poll();

    /*
     * Re-assert the directed wakes while a subscriber queue is still
     * undrained (see hid_backlog): the original edge wake may have been
     * spent on a consumer's generic IPC wait without ever reaching its node
     * block. Paced by USB_WAKE_REASSERT_MS so a wedged consumer costs at
     * most a few dozen syscalls per second instead of a per-report storm.
     */
    if (kernel_tic_ms(0) >= _next_reassert_ms && hid_backlog()) {
        hid_rewake_backlog();
        _next_reassert_ms = kernel_tic_ms(0) + USB_WAKE_REASSERT_MS;
    }

    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (_inputs[i].present) {
            have_inputs = true;
            break;
        }
    }
    /*
     * The controller schedules the interrupt endpoints (in hardware or in
     * the bsp poll path); this loop only drains completed transfers, so
     * sleeping is cheap. Back off while idle, snap back to the floor as
     * soon as a report arrives.
     */
    if (got) {
        _idle_sleep_us = USB_IDLE_SLEEP_MIN_US;
    }
    else if (_usb_sleeping) {
        /* asleep with no report: jump straight to the long cadence */
        _idle_sleep_us = USB_SLEEP_IDLE_MAX_US;
    }
    else if (_idle_sleep_us < USB_IDLE_SLEEP_MAX_US) {
        _idle_sleep_us <<= 1;
        if (_idle_sleep_us > USB_IDLE_SLEEP_MAX_US) {
            _idle_sleep_us = USB_IDLE_SLEEP_MAX_US;
        }
    }
    else if (_idle_sleep_us > USB_IDLE_SLEEP_MAX_US) {
        /* just woken: drop back from the sleep cadence at once */
        _idle_sleep_us = USB_IDLE_SLEEP_MAX_US;
    }
    /* live video: keep the loop at 1ms so isoc TDs are re-armed and
       frames assembled without waiting out the idle backoff */
    if (bsp_usb_uvc_streaming != NULL && bsp_usb_uvc_streaming()) {
        usb_unlock();
        usleep(1000);
        return 0;
    }
    usb_unlock();
    usleep(have_inputs ? _idle_sleep_us :
        (_usb_sleeping ? USB_SLEEP_IDLE_MAX_US : USB_NO_INPUT_SLEEP_US));
    return 0;
}

/*
 * Textual status query served on the device node (dev_cmd). "kbd_state"
 * reports whether a USB keyboard is currently enumerated, so hid_keybd can
 * track connect/unplug: an unplug does not fail its subscriber reads (the
 * node stays mounted, reports just stop), so it must be able to ask.
 * keyboard=1 means a keyboard input slot is present -- a boot/report
 * keyboard, or a composite interface carrying a keyboard collection.
 */
static char* __usb_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p);
static char* usb_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    usb_lock();
    char* r = __usb_dev_cmd(dev, from_pid, argc, argv, p);
    usb_unlock();
    return r;
}
static char* __usb_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    (void)dev;
    (void)from_pid;
    (void)p;

    if (argc <= 0)
        return NULL;
    /* powerd sleep/wake fan-out: relax the idle poll and hotplug scan while
       the board sleeps so this core can stay PSCI-parked. */
    if (strcmp(argv[0], "sleep") == 0 || strcmp(argv[0], "wake") == 0) {
        _usb_sleeping = strcmp(argv[0], "sleep") == 0;
        char* ret = (char*)malloc(8);
        if (ret == NULL)
            return NULL;
        snprintf(ret, 8, "%s\n", argv[0]);
        return ret;
    }
    if (strcmp(argv[0], "kbd_state") != 0)
        return NULL;

    int present = 0;
    for (int i = 0; i < USB_MAX_INPUTS; ++i) {
        if (_inputs[i].present &&
                (_inputs[i].type == HID_INPUT_KEYBOARD ||
                 _inputs[i].kbd_report_id != 0)) {
            present = 1;
            break;
        }
    }
    char* ret = (char*)malloc(24);
    if (ret == NULL)
        return NULL;
    snprintf(ret, 24, "keyboard=%d\n", present);
    return ret;
}

/*
 * PD/SPMI port-management poll on its own thread. bsp_usb_prescan() probes
 * the USB-C PD controllers over SPMI (~140ms per pass on apple/m4); running
 * it inside usb_step stalled HID report dispatch for that whole window once
 * per scan tick, because usb_poll_inputs() runs after it on the same thread.
 * It touches no USB transfer state: the only controller mutation it can
 * trigger is bsp_usb_reorient_pd_port(), which refuses to run while any
 * device is attached (_xhc_dev_count > 0), so it never disturbs a controller
 * that is serving HID traffic. Keeping it off the poll thread (and off
 * usb_lock) leaves input latency unaffected by the slow SPMI probe.
 */
static void* usb_prescan_thread(void* p) {
    (void)p;
    for (;;) {
        usleep((_usb_sleeping ? USB_SLEEP_SCAN_INTERVAL_MS :
            USB_SCAN_INTERVAL_MS) * 1000u);
        if (bsp_usb_prescan != NULL)
            bsp_usb_prescan();
    }
    return NULL;
}

int main(int argc, char** argv) {
    const char* mnt_point = "/dev/usb0";
    bool rootfs_probe = false;
    for (int i = 1; i < argc; ++i) {
        if (strcmp(argv[i], "--no-msc-mount") == 0) {
            rootfs_probe = true;
        }
        else if (argv[i][0] != '-') {
            mnt_point = argv[i];
        }
    }
    vdevice_t dev;

    /*
     * bsp_usb_init() never fails: on controller bring-up errors it logs
     * and degrades to "no usb", because exiting before device_run() would
     * leave ipcserv spinning in ipc_wait_ready() and hang init.rd forever.
     * With no controller every bsp call is a safe no-op and /dev/usb0
     * stays readable (empty).
     */
    slog("usbhostd: init begin node=%s rootfs_probe=%d\n", mnt_point,
            rootfs_probe ? 1 : 0);
    bsp_usb_init();
    slog("usbhostd: bsp init returned root_ports=%d\n",
            bsp_usb_root_port_count());
    if (rootfs_probe && bsp_usb_set_msc_auto_mount != NULL)
        bsp_usb_set_msc_auto_mount(false);

    memset(_devs, 0, sizeof(_devs));
    memset(_inputs, 0, sizeof(_inputs));

    /* first scan right away so boot-attached devices come up fast */
    usb_scan_root_ports();
    _next_scan_ms = kernel_tic_ms(0) + USB_SCAN_INTERVAL_MS;

    memset(&dev, 0, sizeof(dev));
    strcpy(dev.desc, "usb-hid");
    dev.loop_step = usb_step;
    /* poll loop on its own thread so a MSC/BT transfer held under usb_lock
     * by an IPC worker never stalls HID polling indefinitely */
    dev.loop_step_threaded = true;
    dev.open = usb_hid_open;
    dev.close = usb_hid_close;
    dev.read = usb_hid_read;
    dev.fcntl = usb_hid_fcntl;
    dev.check_poll_events = usb_hid_poll;
    /* USBMSC_CMD_* sector I/O for a claimed mass-storage device;
       platforms without MSC always return -1 */
    dev.dev_cntl = usb_dev_cntl;
    /* "kbd_state" text query: keyboard presence for hid_keybd's unplug detect */
    dev.cmd = usb_dev_cmd;
    /* multi-task: synchronous MSC/BT dev_cntl I/O runs on kernel IPC workers
     * under usb_lock, off the ipc_disable main context that previously
     * starved sdfsd rootfs I/O on the shared USB disk and wedged fork. */
    _host_dev = &dev;
    if (bsp_usb_set_yield_hook != NULL)
        bsp_usb_set_yield_hook(usb_msc_yield);
    /* BSP-level waits (command/transfer/reset timeouts) drain HID in place;
       see usb_wait_drain for why this hook must keep usb_lock held. */
    if (bsp_usb_set_wait_hook != NULL)
        bsp_usb_set_wait_hook(usb_wait_drain);
    /* PD/SPMI port management off the HID poll thread (see usb_prescan_thread) */
    if (bsp_usb_prescan != NULL) {
        pthread_t prescan_tid;
        if (pthread_create(&prescan_tid, NULL, usb_prescan_thread, NULL) == 0)
            pthread_detach(prescan_tid);
    }
    return device_run(&dev, mnt_point, FS_TYPE_CHAR, 0444, true);
}
