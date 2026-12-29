#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <ewoksys/vfs.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/mmio.h>
#include <ewoksys/proc.h>
#include <ewoksys/kernel_tic.h>
#include <mouse/mouse.h>
#include <fcntl.h>

/*
 * Event queue cap: never more than 8 events sit between this driver and
 * its reader. xmouse consumes at ~330 events/s while this driver produces
 * at most ~200/s (100Hz flush x move+wheel), so the queue normally stays
 * nearly empty; the cap is a hard bound for a wedged/slow reader.
 */
#define CACHE_SIZE (8)

/* retry cadence while /dev/usb0 is not there yet */
#define HID_CONNECT_SLEEP_US 200000u

/*
 * Movement/wheel coalescing cadence: pending deltas are flushed at most
 * once per interval, capping the event rate on /dev/mouse0 at 250Hz even
 * for 1000Hz USB mice while keeping cursor latency under ~4ms. Button
 * DOWN/UP events are NEVER coalesced - they bypass this path and are
 * pushed immediately.
 */
#define MOUSE_FLUSH_MS 4u
#define HID_WAIT_FALLBACK_US 20000u

/*
 * BT mode (argv[3] == "bt"): the upstream is btd's /dev/bt0 instead of
 * usbhostd's /dev/usb0. The wire protocol is identical (libhid subscriber
 * queue, report id 1); the deltas are:
 *  - the wait is bounded (BT_WAIT_REPORT_US): an idle BT mouse produces
 *    zero traffic, so the daemon must wake on its own to run the attach
 *    poller and to hit the flush grid below;
 *  - every BT_ATTACH_POLL_MS the poller asks btd for the HID session state
 *    and, while none is up, issues "hid_open <addr>" to the first
 *    connected pointing device of the "devices" listing;
 *  - the flush grid is 20ms (radio-friendly instead of the USB 10ms) and
 *    is enforced by parking until the deadline inside the bounded wait
 *    rather than by an inline sleep after the drain.
 */
#define BT_WAIT_REPORT_US 500000u
#define BT_ATTACH_POLL_MS 2000u
#define MOUSE_FLUSH_MS_BT 20u

/*
 * /dev/usb0 subscriber-queue protocol (see libs/usb/usb_defs.h): fixed
 * 7-byte pointer events, queue depth 32. One read sized for the whole
 * queue drains an entire backlog in a single vfsd/usbhostd round-trip;
 * the old one-event-per-read drain paid that round-trip per report,
 * which is exactly the load a 1000Hz mouse drives on raspi5.
 */
#define HID_EVT_SIZE 7
#define HID_QUEUE_DEPTH 32
#define MOUSE_DRAIN_SIZE (HID_QUEUE_DEPTH * HID_EVT_SIZE)

static int hid = -1;
static const char* _dev_point = "/dev/usb0";
static bool _bt_mode = false;
static uint32_t _flush_ms = MOUSE_FLUSH_MS;
/* cached fsinfo of the open /dev/usb0 fd: node id and mount pid stay stable
   for the whole mount, so the wait path does not pay a VFS_GET_BY_FD IPC */
static fsinfo_t _hid_info;
/* contiguous event queue: queued events live in [0, mouse_data_count);
   read pops slot 0, push appends, eviction removes a slot in the middle */
static mouse_evt_t mouse_data[CACHE_SIZE];
static int mouse_data_count = 0;
static uint8_t last_btn = 0;
/* coalesced movement/wheel waiting for the next flush tick */
static int pend_dx = 0;
static int pend_dy = 0;
static int pend_wheel = 0;
static uint64_t last_flush_ms = 0;

/*
 * Queue-full eviction policy: button DOWN/UP edges are NEVER dropped.
 * Make room by removing, in priority order, the oldest coalesced movement
 * (button==NONE), then the oldest wheel event; only if the queue is made
 * up entirely of button edges (pathological: reader wedged through 8+
 * clicks) is the incoming event refused instead of evicting a queued one.
 * memmove keeps the surviving events in their original relative order.
 */
static void mouse_push_evt(uint8_t state, uint8_t button, int16_t x, int16_t y) {
    if (mouse_data_count >= CACHE_SIZE) {
        int victim = -1;
        for (int i = 0; i < mouse_data_count; i++) {
            if (mouse_data[i].state == MOUSE_STATE_MOVE &&
                    mouse_data[i].button == MOUSE_BUTTON_NONE) {
                victim = i; /* oldest coalesced movement */
                break;
            }
        }
        if (victim < 0) {
            for (int i = 0; i < mouse_data_count; i++) {
                if (mouse_data[i].state == MOUSE_STATE_MOVE) {
                    victim = i; /* oldest wheel event */
                    break;
                }
            }
        }
        if (victim < 0)
            return; /* nothing but button edges queued: keep them all */
        memmove(&mouse_data[victim], &mouse_data[victim + 1],
                (size_t)(mouse_data_count - victim - 1) * sizeof(mouse_evt_t));
        mouse_data_count--;
    }
    mouse_evt_t* evt = &mouse_data[mouse_data_count++];
    memset(evt, 0, sizeof(mouse_evt_t));
    evt->type = MOUSE_TYPE_REL;
    evt->state = state;
    evt->button = button;
    evt->x = x;
    evt->y = y;
}

static uint8_t hid_btn_to_mouse(uint8_t mask) {
    if (mask & 0x01)
        return MOUSE_BUTTON_LEFT;
    if (mask & 0x02)
        return MOUSE_BUTTON_RIGHT;
    if (mask & 0x04)
        return MOUSE_BUTTON_MID;
    return MOUSE_BUTTON_NONE;
}

static int16_t clamp_i16(int v) {
    if (v > 32767)
        return 32767;
    if (v < -32768)
        return -32768;
    return (int16_t)v;
}

/*
 * Emit the coalesced movement/wheel as at most two events (one move plus
 * one scroll direction) and restart the flush window. Wheel notches inside
 * one window collapse into a single directional event to stay under the
 * 100Hz cap; physical wheel rates are far below that, so no notch a user
 * can produce is actually lost.
 */
static void mouse_flush_pending(void) {
    if (pend_dx != 0 || pend_dy != 0) {
        mouse_push_evt(MOUSE_STATE_MOVE, MOUSE_BUTTON_NONE,
                clamp_i16(pend_dx), clamp_i16(pend_dy));
    }
    if (pend_wheel > 0)
        mouse_push_evt(MOUSE_STATE_MOVE, MOUSE_BUTTON_SCROLL_UP, 0, 0);
    else if (pend_wheel < 0)
        mouse_push_evt(MOUSE_STATE_MOVE, MOUSE_BUTTON_SCROLL_DOWN, 0, 0);
    pend_dx = 0;
    pend_dy = 0;
    pend_wheel = 0;
    last_flush_ms = kernel_tic_ms(0);
}

static void mouse_handle_report(uint8_t btn, int8_t dx, int8_t dy, int8_t wheel) {
    uint8_t pressed = btn & (uint8_t)~last_btn;
    uint8_t released = last_btn & (uint8_t)~btn;
    last_btn = btn;

    if (pressed || released) {
        /*
         * Button edges are never coalesced or delayed by the flush cadence:
         * drop any queued movement first (keeps move-then-click ordering),
         * then push the edge immediately.
         */
        mouse_flush_pending();
        if (pressed)
            mouse_push_evt(MOUSE_STATE_DOWN, hid_btn_to_mouse(pressed), dx, dy);
        else
            mouse_push_evt(MOUSE_STATE_UP, hid_btn_to_mouse(released), dx, dy);
    }
    else if (dx != 0 || dy != 0) {
        pend_dx += dx;
        pend_dy += dy;
    }

    if (wheel != 0)
        pend_wheel += wheel;
}

static int _read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node,
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    (void)node;

    if (size < (int)sizeof(mouse_evt_t))
        return -1;

    if (mouse_data_count > 0) {
        memcpy(buf, &mouse_data[0], sizeof(mouse_evt_t));
        memmove(&mouse_data[0], &mouse_data[1],
                (size_t)(mouse_data_count - 1) * sizeof(mouse_evt_t));
        mouse_data_count--;
        return sizeof(mouse_evt_t);
    }
    return VFS_ERR_RETRY;
}

static uint32_t mouse_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)node;
    (void)p;

    if (mouse_data_count > 0) {
        return VFS_EVT_RD;
    }
    return 0;
}

static int set_report_id(int fd, int id) {

    proto_t in;
    PF->init(&in)->addi(&in, id);
    int ret = vfs_fcntl(fd, 0, &in , NULL);
    PF->clear(&in);
    return ret;
}

/*
 * usbhostd only creates /dev/usb0 once the bsp_usb layer has brought up
 * the controller, and a USB mouse may be plugged in (or enumerated) well
 * after boot. This is retried from the loop instead of before device_run(), so
 * /dev/mouse0 gets registered immediately: ipcserv waits for that
 * registration before init.rd moves on, and blocking here would stall the
 * whole boot on a machine with no mouse attached.
 */
static bool hid_connect(void) {
    int fd;
    if (hid >= 0)
        return true;
    /*
     * Single-task loop_step can be hijacked by an incoming IPC request at any
     * preemption point. The injected handler may allocate (vdevice do_read/
     * do_cmd, dev_cmd replies), and the heap lock is a non-recursive
     * process-local spinlock: a main frame saved inside malloc/free would hold
     * it while the handler spins forever in trunk_lock_heap. Mask IPC across
     * the heap-using helpers; outbound IPC still completes while disabled.
     */
    ipc_disable();
    /*
     * O_NONBLOCK: this driver waits in hid_wait_report() instead of inside
     * read(). Empty-queue reads must return EAGAIN immediately so the drain
     * loop terminates and the wait path stays in control of when to sleep.
     */
    fd = open(_dev_point, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        ipc_enable();
        return false;
    }
    if (set_report_id(fd, 1) != 0) {
        close(fd);
        ipc_enable();
        return false;
    }
    if (vfs_get_by_fd(fd, &_hid_info) != 0 || _hid_info.node == 0) {
        close(fd);
        ipc_enable();
        return false;
    }
    /*
     * Register on the node's read wait queue once and keep it permanently:
     * hid_wait_report() then needs only proc_block_by(). wait_queue_push
     * dedupes a same-waiter same-node entry, so reconnects cannot pile up.
     */
    proto_t in;
    PF->init(&in)->
        addi(&in, _hid_info.node)->
        addi(&in, VFS_EVT_RD);
    ipc_call(get_vfsd_pid(), VFS_BLOCK, &in, NULL);
    PF->clear(&in);
    hid = fd;
    ipc_enable();
    return true;
}

/*
 * Wait until the per-fd subscriber queue on /dev/usb0 holds a report.
 *
 * The waiter registration is set up once in hid_connect() and never
 * removed, so waiting is a single proc_block_by(): the kernel parks us
 * with zero IPCs until usbhostd's vfs_wakeup() fires
 * proc_wakeup_by(pid, node) through vfsd. If the wakeup lands while we
 * are still RUNNING (mid-drain, or a spurious wake), the kernel latches
 * the token and proc_block_by() consumes it instead of sleeping - no edge
 * can be lost, and a spurious wake (a keyboard report hitting the shared
 * usb0 node, or an IPC preempting the block) costs one empty read before
 * we sleep again instead of the old register/dev_poll/unblock round trip.
 *
 * Readiness is deliberately NOT checked through poll events: the node's
 * sticky RD bit is set by every vfs_wakeup() and never cleared, and
 * vfs_get_poll_events() falls back to exactly those sticky bits when its
 * own dev_poll IPC fails - trusting them turned the wait loop into a
 * sleepless busy-spin ("stutter, then the mouse dies"). A stale wake only
 * costs one empty read; a missed one cannot happen because the
 * registration never goes away.
 */
static uint64_t _node_sync_ms = 0;

/* After switchroot the boot-RAMFS mount of /dev/usb0 is remounted at a new
   vfs node id.  Our open fd keeps working, but a block on the old node token
   is no longer woken by usbhostd's node-scoped edge; sync the waiter token to
   the new /dev/usb0 node so input keeps low-latency wakeups. */
static void hid_node_sync(void) {
    if (_bt_mode)
        return;
    uint64_t now = kernel_tic_ms(0);
    if (now - _node_sync_ms < 100u)
        return;
    _node_sync_ms = now;
    /* heap-using helpers: mask IPC hijack, see hid_connect() */
    ipc_disable();
    fsinfo_t cur;
    memset(&cur, 0, sizeof(cur));
    if (vfs_get_by_name(_dev_point, &cur) != 0 || cur.node == 0 ||
            cur.node == _hid_info.node) {
        ipc_enable();
        return;
    }
    _hid_info = cur;
    proto_t in;
    PF->init(&in)->addi(&in, _hid_info.node)->addi(&in, VFS_EVT_RD);
    ipc_call(get_vfsd_pid(), VFS_BLOCK, &in, NULL);
    PF->clear(&in);
    ipc_enable();
}

static void hid_wait_report(void) {
    if (!_bt_mode) {
        /* bounded wait as well: a token staleness must never wedge input */
        proc_block_timeout(_hid_info.node, HID_WAIT_FALLBACK_US);
        return;
    }
    /* BT mode, bounded wait: an idle BT mouse produces no wakeup traffic,
       so the daemon parks at most BT_WAIT_REPORT_US - and only up to the
       next flush-grid point when movement is pending, so the 20ms cadence
       is kept without a separate timer. */
    uint32_t wait_us = BT_WAIT_REPORT_US;
    if (pend_dx != 0 || pend_dy != 0 || pend_wheel != 0) {
        uint64_t now = kernel_tic_ms(0);
        uint64_t next = last_flush_ms + _flush_ms;
        if (now >= next)
            return; /* grid point reached: flush first, wait afterwards */
        uint32_t grid_us = (uint32_t)(next - now) * 1000u;
        if (grid_us < wait_us)
            wait_us = grid_us;
    }
    proc_block_timeout(_hid_info.node, wait_us);
}

/*
 * BT mode only: walk btd's device list and open a HID session on the first
 * connected device that can carry reports - a classic peripheral whose
 * class of device marks a keyboard/pointer (major 0x05, minor non-zero),
 * or any LE device (hid_open on an LE address drives the LE/HOGP bring-up
 * inside btd). One session at a time; the caller paces the retries.
 */
static void bt_try_attach_hid(void) {
    char* list = dev_cmd(_dev_point, "devices");
    if (list == NULL)
        return;

    char* save = NULL;
    for (char* line = strtok_r(list, "\n", &save); line != NULL;
            line = strtok_r(NULL, "\n", &save)) {
        char addr[24];
        unsigned int cod = 0;
        int connected = 0;
        int le = 0;

        if (strstr(line, "device ") == NULL)
            continue;
        if (sscanf(line, "%*d: device %23s class=0x%x rssi=%*d connected=%d paired=%*d le=%d",
                addr, &cod, &connected, &le) != 4)
            continue;
        if (!connected)
            continue;
        if (!((((cod >> 8) & 0x1f) == 0x05 && (cod & 0xc0) != 0) || le))
            continue;

        char cmd[40];
        snprintf(cmd, sizeof(cmd), "hid_open %s", addr);
        char* ret = dev_cmd(_dev_point, cmd);
        printf("hid_moused: attach %s: %s\n", addr, ret != NULL ? ret : "no_reply");
        if (ret != NULL)
            free(ret);
        break;
    }
    free(list);
}

static int _loop(vdevice_t* dev, void* p) {
    (void)p;

    if (!hid_connect()) {
        usleep(HID_CONNECT_SLEEP_US);
        return 0;
    }

    /*
     * Event-driven wait: the kernel parks us (zero IPCs) until usbhostd's
     * vfs_wakeup() fires, so an idle mouse costs nothing instead of the old
     * ~250 blind poll iterations per second. hid_wait_report() verifies
     * readiness through the live per-fd queue only, never the sticky node
     * bits, so a failed IPC can neither busy-spin nor wedge us forever.
     */
    hid_wait_report();
    hid_node_sync();

    /*
     * Drain every queued report in one pass: reads are O_NONBLOCK, so the
     * loop stops at the first EAGAIN. Each read fetches a whole batch
     * (up to the full queue depth) from usbhidsrv's batched queue_pop, so
     * a backlog costs one vfsd/usbhostd round-trip, not one per report.
     * Draining keeps cursor latency flat when wakeups coalesce or a burst
     * arrives; a plain one-report-per-pass scheme amplifies backlog into
     * visible lag under load.
     */
    bool failed = false;
    uint8_t buf[MOUSE_DRAIN_SIZE];
    while (true) {
        int res = read(hid, buf, sizeof(buf));
        if (res >= HID_EVT_SIZE) {
            /* Mask IPC only over the shared-queue/state update itself: the
               outbound read above may block behind usbhostd/rootfs I/O and
               disabling IPC across it parks every consumer request. */
            ipc_disable();
            /* payload per event: buttons, dx, dy, wheel (deltas signed) */
            for (int off = 0; off + HID_EVT_SIZE <= res; off += HID_EVT_SIZE) {
                mouse_handle_report(buf[off], (int8_t)buf[off + 1],
                        (int8_t)buf[off + 2], (int8_t)buf[off + 3]);
            }
            ipc_enable();
            if (res < (int)sizeof(buf)) {
                break; /* short batch: the queue ran dry */
            }
            continue;
        }
        if (res < 0 && errno != EAGAIN) {
            /* hard failure (node gone / usbhostd restarted): reconnect */
            failed = true;
        }
        break;
    }
    /*
     * IPC stays enabled through the post-drain bookkeeping; mask only the
     * short sections that allocate (dev_cmd) or mutate the shared event
     * queue / pending deltas (flush, reconnect reset).
     */
    if (failed) {
        ipc_disable();
        close(hid);
        hid = -1;
        memset(&_hid_info, 0, sizeof(fsinfo_t));
        ipc_enable();
        usleep(HID_CONNECT_SLEEP_US);
        return 0;
    }

    /* BT mode: keep the HID session attach attempt going while no session
       is up (a BT mouse asleep at boot, or paired after the daemon
       started, connects through this poller; the bounded wait above is
       what lets it run with zero report traffic) */
    if (_bt_mode) {
        static uint64_t last_attach_ms = 0;
        uint64_t now = kernel_tic_ms(0);
        if (now - last_attach_ms >= BT_ATTACH_POLL_MS) {
            last_attach_ms = now;
            ipc_disable();
            char* st = dev_cmd(_dev_point, "hid_state");
            bool session_up = st != NULL && strstr(st, "active=1") != NULL;
            if (st != NULL)
                free(st);
            if (!session_up)
                bt_try_attach_hid();
            ipc_enable();
        }
    }

    /*
     * Flush coalesced movement/wheel at most once per _flush_ms so the
     * event rate on /dev/mouse0 never exceeds the cadence. Button edges
     * were already pushed during the drain above; reports arriving while
     * we sleep here queue up on the upstream node and are drained
     * (buttons included, none lost) on the next loop pass - a click
     * during the window waits at most one flush interval.
     * USB mode sleeps inline to the grid point; BT mode already enforced
     * the deadline by parking in hid_wait_report(), so it only checks.
     */
    if (pend_dx != 0 || pend_dy != 0 || pend_wheel != 0) {
        uint64_t now = kernel_tic_ms(0);
        if (_bt_mode) {
            if (now - last_flush_ms >= _flush_ms) {
                ipc_disable();
                mouse_flush_pending();
                ipc_enable();
            }
        }
        else {
            uint64_t next = last_flush_ms + _flush_ms;
            if (now < next)
                usleep((uint32_t)((next - now) * 1000u));
            ipc_disable();
            mouse_flush_pending();
            ipc_enable();
        }
    }

    /*
     * Level-triggered wakeup for /dev/mouse0 readers: re-assert VFS_EVT_RD
     * while the queue still has unread events, not only on the edge when a
     * new report arrives, so a blocked xmouse cannot sleep on data that is
     * already queued for it.
     */
    if(mouse_data_count > 0) {
        vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
    }
    return 0;
}

int main(int argc, char** argv) {
    const char* mnt_point = argc > 1 ? argv[1]: "/dev/mouse0";
    if (argc > 2) {
        _dev_point = argv[2];
    }
    /* argv[3] == "bt": the upstream is btd (e.g. /dev/bt0), run in BT mode */
    if (argc > 3 && strcmp(argv[3], "bt") == 0) {
        _bt_mode = true;
        _flush_ms = MOUSE_FLUSH_MS_BT;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "mouse");
    dev.loop_step = _loop;
    dev.read = _read;
    dev.check_poll_events = mouse_check_poll_events;
    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0444, false);
    return 0;
}
