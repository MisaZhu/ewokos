#include <stdio.h>
#include <stdlib.h>
#include <stdbool.h>
#include <unistd.h>
#include <string.h>
#include <errno.h>
#include <ewoksys/vfs.h>
#include <ewoksys/klog.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/mmio.h>
#include <ewoksys/charbuf.h>
#include <ewoksys/syscall.h>
#include <ewoksys/proc.h>
#include <ewoksys/interrupt.h>
#include <ewoksys/timer.h>
#include <ewoksys/kernel_tic.h>
#include <fcntl.h>
#include <ewoksys/keydef.h>

#define KEY_MOD_LCTRL  0x01
#define KEY_MOD_LSHIFT 0x02
#define KEY_MOD_LALT   0x04
#define KEY_MOD_LMETA  0x08
#define KEY_MOD_RCTRL  0x10
#define KEY_MOD_RSHIFT 0x20
#define KEY_MOD_RALT   0x40
#define KEY_MOD_RMETA  0x80

#define HID_KEYBOARD_REPORT_SIZE 8
#define HID_KEYBOARD_FIRST_KEY_IDX 2
#define MAX_KEY 6 /* standard boot keyboard snapshot: mod, reserved, key[6] */

/* re-check cadence used while keys are held: some keyboards go silent
   between the press and release reports, so an unbounded kernel block
   could stall the level-triggered wakeups of /dev/keyb0 readers */
#define HID_WAIT_FALLBACK_US 20000u
/* retry cadence while /dev/usb0 is not there yet */
#define HID_CONNECT_SLEEP_US 200000u

/*
 * BT mode (argv[3] == "bt"): the upstream is btd's /dev/bt0 instead of
 * usbhostd's /dev/usb0. The wire protocol is identical (libhid subscriber
 * queue, report id 2); the deltas are:
 *  - the idle wait is bounded (BT_WAIT_REPORT_US): an idle BT keyboard
 *    produces zero traffic, so the daemon must wake on its own to run
 *    the attach poller;
 *  - every BT_ATTACH_POLL_MS the poller asks btd for the HID session
 *    state and, while none is up, issues "hid_open <addr>" to the first
 *    connected peripheral of the "devices" listing.
 */
#define BT_WAIT_REPORT_US 500000u
#define BT_ATTACH_POLL_MS 2000u

/*
 * USB mode: an unplug does NOT fail our subscriber reads -- usbhostd keeps
 * /dev/usb0 mounted and simply stops delivering keyboard reports -- so the
 * idle wait is bounded and the loop polls usbhostd's "kbd_state" for real
 * keyboard presence. A 20ms bound matches the mouse driver so a stale
 * switchroot waiter token can never add a long wake-up stall; the presence
 * query itself stays at 500ms.
 */
#define USB_KBD_WAIT_US 20000u
#define USB_KBD_POLL_MS 500u

/*
 * Subscriber-queue protocol (libs/hid): fixed 8-byte keyboard snapshots,
 * queue depth 32. One read sized for the whole queue drains an entire
 * backlog in a single vfsd round-trip (same batching hid_moused uses);
 * the old one-report-per-read drain paid that round-trip per snapshot,
 * which a 1000Hz gaming keyboard or a BLE report burst drives hard.
 */
#define HID_QUEUE_DEPTH 32
#define KEYB_DRAIN_SIZE (HID_QUEUE_DEPTH * HID_KEYBOARD_REPORT_SIZE)

/*
 * Cap the drain/wakeup pass rate at 500Hz: gaming keyboards report at up
 * to 1000Hz, and without pacing every report would wake the loop for a
 * full drain pass. Pacing is lossless here - every report is a complete
 * state snapshot and the drain keeps only the newest one anyway, so
 * coalescing passes changes nothing the reader could observe. 2ms keeps
 * key latency low on a 1ms-report keyboard while bounding loop wakeups.
 * The keys-held repeat stream runs at the slower HID_WAIT_FALLBACK_US
 * cadence and is unaffected.
 */
#define KEYB_PASS_MS 2u

static int hid = -1;
static const char* _dev_point = "/dev/usb0";
static bool _bt_mode = false;
/* cached fsinfo of the open /dev/usb0 fd: node id and mount pid stay stable
   for the whole mount, so the wait path does not pay a VFS_GET_BY_FD IPC */
static fsinfo_t _hid_info;

/* current held-key state, refreshed by each HID report snapshot. This is
 * the live level a caught-up reader keeps polling (see the fallback serve
 * in keyb_read) for its hold/repeat timers */
static uint8_t _mod = 0;
static uint8_t _keys[MAX_KEY];
static int _key_count = 0;
/*
 * SNAPSHOT-TRANSITION QUEUE (loss-proof serve path).
 *
 * /dev/keyb0 readers diff CONSECUTIVE reads: bytes that appear are presses,
 * bytes that vanish are releases, an empty read releases everything. The old
 * serve path handed them the CURRENT held level plus a single-shot
 * "empty read" release latch. That model loses data whenever the reader is
 * away for an entire state change: a press served as the held level is gone
 * the moment the release report lands, so a reader that was busy elsewhere
 * (deskd's kbd_thread parked on its compositor lock, or asleep in its idle
 * poll) misses the press and only ever sees the release -- the keystroke
 * vanishes. A tap latch only closes this for press+release pairs that
 * collapse inside ONE drain pass, which human typing (30-60ms per key,
 * 4ms passes) never produces -- exactly the missing letters seen under
 * fast typing.
 *
 * Instead every DISTINCT snapshot the drain sees is APPENDED to a queue:
 * press, chord change, mod change, release, in order. A read pops exactly
 * one snapshot, so no matter how long a reader was away it replays the
 * missed transitions and diffs every press and release. Caught-up readers
 * fall back to the held level below, which keeps the level-driven
 * auto-repeat stream intact (keyb.c/deskd generate repeats from their own
 * hold timers while the held snapshot keeps the node readable). The queue
 * can only overflow for a reader 16+ keystrokes behind; drop the oldest
 * then, any other policy loses keystrokes anyway.
 */
#define SNAP_QUEUE_MAX 32
typedef struct {
    uint8_t mod;
    uint8_t keys[MAX_KEY];
    int count;
} kbd_snapshot_t;
static kbd_snapshot_t _snap_q[SNAP_QUEUE_MAX];
static int _snap_count = 0;
/* dedupe consecutive identical snapshots (keyboard repeat reports while a
 * key is held must not enqueue a press per report) */
static kbd_snapshot_t _last_enq;
/* timestamp of the last drain pass, for the KEYB_PASS_MS rate cap */
static uint64_t _last_pass_ms = 0;
static bool _last_pass_had_report = false;
/*
 * Whether a physical keyboard is currently attached upstream. USB mode
 * latches it on the first report drained and clears it when the upstream
 * node drops (read hard-fails -> reconnect); BT mode mirrors btd's
 * hid_state (active=1). xserverd polls this through the "state" dev_cmd so
 * it can keep the on-screen XIM hidden while a real keyboard is present.
 */
static bool _dev_connected = false;

const char downMap[] = {  
        ' ',' ',' ',' ','a','b','c','d',    'e','f','g','h','i','j','k','l',
        'm','n','o','p','q','r','s','t',    'u','v','w','x','y','z','1','2',
        '3','4','5','6','7','8','9','0',    '\r','\x1b','\b','\t','\x20', '-', '=', '[', 
        ']', '\\', '$', ';', '\'', '`',',','.',     '/',
    };

const char upMap[] = {
        ' ',' ',' ',' ','A','B','C','D',    'E','F','G','H','I','J','K','L',
        'M','N','O','P','Q','R','S','T',    'U','V','W','X','Y','Z','!','@',
        '#','$','%','^','&','*','(',')',    '\r','\x1b','\b','\t','\x20', '_', '+', '{', 
        '}', '|', '$', ':', '\"', '~','<','>',      '?',
};

static uint8_t do_ctrl(char c) {
    /* Standard ASCII control-code mapping for letters:
       Ctrl+a..Ctrl+z -> 0x01..0x1A (so Ctrl+c -> 0x03 = SIGINT,
       Ctrl+d -> 0x04 = EOF, etc.). Non-letters pass through unchanged. */
    if (c >= 'a' && c <= 'z')
        return (uint8_t)(c - 'a' + 1);
    if (c >= 'A' && c <= 'Z')
        return (uint8_t)(c - 'A' + 1);
    return c;
}

uint8_t getKeyChar(uint8_t alt, uint8_t keycode){
    if(keycode > 0 && keycode < sizeof(upMap)){
        if((alt & KEY_MOD_LCTRL) ||(alt & KEY_MOD_RCTRL)){
            return do_ctrl(downMap[keycode]);
        }
        if((alt & KEY_MOD_LSHIFT) ||(alt & KEY_MOD_RSHIFT)){
            return upMap[keycode];
        }else{
            return downMap[keycode];
        }
    }else if(keycode == 0x4f){
        return KEY_RIGHT;
    }else if(keycode == 0x50){
        return KEY_LEFT;
    }else if(keycode == 0x51){
        return KEY_DOWN;
    }else if(keycode == 0x52){
        return KEY_UP;
    }
    return 0;
}

/* Produce the byte stream for one serve.
 *
 * IMPORTANT: this must return >0 bytes whenever keyb_check_poll_events()
 * reports VFS_EVT_RD, otherwise a blocking reader of /dev/keyb0 enters a
 * vfsd sticky-event busy-spin (vfs_block returns immediately because the
 * RD bit is sticky, but read returns VFS_ERR_RETRY -> EAGAIN -> loop).
 * A served EMPTY queued snapshot returns 0 (a valid diff: "release all"),
 * never VFS_ERR_RETRY.
 *
 * Aligned with machine.virt keybd: when getKeyChar() cannot map a held
 * HID keycode (e.g. CapsLock, F-keys, Del, Home/End/PgUp/PgDn, media
 * keys, or any keycode >= sizeof(downMap)), fall back to emitting the
 * raw HID keycode so the consumer sees *something* and the read/poll
 * contract stays consistent.
 */
static int keyb_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node, 
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    (void)node;

    if (_snap_count > 0) {
        /* Pop exactly one queued transition snapshot. A reader that was
           away for several transitions replays them one read at a time, so
           every press AND release is diffed no matter how late it reads.
           An empty snapshot serves a legal 0-length read ("release all"). */
        kbd_snapshot_t s = _snap_q[0];
        _snap_count--;
        if (_snap_count > 0) {
            memmove(_snap_q, _snap_q + 1,
                    (size_t)_snap_count * sizeof(kbd_snapshot_t));
        }
        int num = 0;
        for (int i = 0; i < s.count && num < size; i++) {
            uint8_t c = getKeyChar(s.mod, s.keys[i]);
            if (c != 0) {
                ((char*)buf)[num] = (char)c;
            } else {
                ((char*)buf)[num] = (char)s.keys[i];
            }
            num++;
        }
        return num;
    }
    /* Caught up: re-serve the live held level. Diffing readers need this
       continuous stream for their hold/repeat timers (auto-repeat is
       generated consumer-side at 150ms hold / 50ms repeat), and it is
       what keeps the sticky RD contract above satisfied while keys are
       held. */
    int num = 0;
    for (int i = 0; i < _key_count && num < size; i++) {
        uint8_t c = getKeyChar(_mod, _keys[i]);
        if (c != 0) {
            ((char*)buf)[num] = (char)c;
        } else {
            /* unmapped keycode: pass through raw so poll/read stay
               consistent (matches machine.virt keybd behavior) */
            ((char*)buf)[num] = (char)_keys[i];
        }
        num++;
    }
    if (num > 0) {
        return num;
    }
    return VFS_ERR_RETRY;
}

static uint32_t keyb_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)node;
    (void)p;

    return (_snap_count > 0 || _key_count > 0) ?
            VFS_EVT_RD : 0;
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
 * the controller, and a USB keyboard may be plugged in (or enumerated) well
 * after boot. This is attempted from the loop instead of before
 * device_run(), so /dev/keyb0 gets registered immediately: ipcserv waits
 * for that registration before init.rd moves on, and blocking here would
 * stall the whole boot on a machine with no keyboard attached.
 */
static bool hid_connect(void) {
    int fd;

    if (hid >= 0) {
        return true;
    }
    /*
     * The connect path allocates (proto buffers, VFS lookups) while running
     * in the single-task loop_step, which the kernel may hijack for an IPC
     * request at any preemption point. The injected handler allocates too
     * (keyb_dev_cmd returns a malloc'd string; do_read mallocs large reads),
     * and the heap lock is a non-recursive process-local spinlock: a main
     * frame saved inside malloc/free would hold it while the handler spins
     * forever in trunk_lock_heap. Mask IPC across the heap-using helpers;
     * outbound IPC (open/vfsd calls) still completes while disabled.
     */
    ipc_disable();
    fd = open(_dev_point, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        ipc_enable();
        return false;
    }
    if (set_report_id(fd, 2) != 0) {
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
     * hid_wait_report() then needs only proc_block_by()/usleep.
     * wait_queue_push dedupes a same-waiter same-node entry, so reconnects
     * cannot pile up.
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
 * removed, so when idle the wait is a single proc_block_by(): the kernel
 * parks us with zero IPCs until usbhostd's vfs_wakeup() fires
 * proc_wakeup_by(pid, node) through vfsd. Wakeups landing while we are
 * RUNNING are latched by the kernel and consumed by proc_block_by()
 * instead of sleeping, so no edge can be lost, and a spurious wake (xim's
 * 20ms non-blocking polls of /dev/keyb0 preempt the block through IPC, or
 * a mouse report hits the shared usb0 node) costs one empty read before
 * we sleep again - the old per-pass register/dev_poll/unblock round trip
 * burned ~4 IPCs on every such wake, which is exactly why this driver
 * still showed CPU while the idle mouse did not.
 *
 * Difference from the mouse: while keys are HELD we never block unbounded.
 * Some keyboards send no repeat reports between the press and the release
 * snapshot, and /dev/keyb0 readers rely on this driver's level-triggered
 * wakeups to keep seeing the held-key stream, so the hold case uses a
 * bounded timed block instead: it still keeps the cadence when the keyboard
 * goes silent, but a report edge (release/new press) wakes us early.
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
    if (_key_count > 0) {
        /*
         * Timed block on the usb0 node token instead of usleep():
         * usbhostd's wakeups carry the node token, so a report arriving
         * while keys are held releases the wait early; the deadline keeps
         * the level-triggered cadence when the keyboard sends no repeats.
         * proc_block_timeout() drops the latched generic token-0 wakes
         * xim's /dev/keyb0 poll IPCs leave behind, so they cannot break
         * the pacing.
         */
        proc_block_timeout(_hid_info.node, HID_WAIT_FALLBACK_US);
    }
    else if (_bt_mode) {
        /* BT mode, bounded idle wait: an idle BT keyboard produces no
           wakeup traffic, so the daemon must wake on its own or the
           attach poller in loop() would never run */
        proc_block_timeout(_hid_info.node, BT_WAIT_REPORT_US);
    }
    else {
        /* USB idle wait is bounded so the keyboard-presence poller in
           loop() runs even while an idle keyboard sends no reports */
        proc_block_timeout(_hid_info.node, USB_KBD_WAIT_US);
    }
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
        printf("hid_keybd: attach %s: %s\n", addr, ret != NULL ? ret : "no_reply");
        if (ret != NULL)
            free(ret);
        break;
    }
    free(list);
}

static int loop(vdevice_t* dev, void* p) {
    (void)p;

    if (!hid_connect()) {
        usleep(HID_CONNECT_SLEEP_US);
        return 0;
    }

    /*
     * Event-driven wait: the kernel parks us (zero IPCs) until usbhostd's
     * vfs_wakeup() fires, so an idle keyboard costs nothing instead of the
     * old endless poll loop with its exponential backoff sleep.
     * hid_wait_report() verifies readiness through the live per-fd queue
     * only, never the sticky node bits, so a failed IPC can neither
     * busy-spin nor wedge us forever; while keys are held it keeps a
     * bounded cadence for the level-triggered wakeups below.
     */
    hid_node_sync();
    hid_wait_report();
    hid_node_sync();

    /*
     * Rate cap: never run a drain pass sooner than KEYB_PASS_MS after the
     * previous one, so a 1000Hz keyboard cannot drive the loop above 100Hz.
     * Reports arriving during this paced sleep queue up on /dev/usb0 (the
     * edge wakeup is latched, so the next hid_wait_report() returns at
     * once). Batching is safe because the drain below appends every distinct
     * snapshot transition to the serve queue, so a press that was already
     * released inside the batch is still delivered. The
     * keys-held path already sleeps 20ms in hid_wait_report(), so this is
     * a no-op there and only bites on the idle/edge-driven path.
     */
    uint64_t now = kernel_tic_ms(0);
    uint64_t next = _last_pass_ms + KEYB_PASS_MS;
    /* Like mouse button edges, the first report after an idle timeout must
       not wait for the rate grid: only cap a pass that follows a report. */
    if (now < next && _last_pass_had_report)
        usleep((uint32_t)((next - now) * 1000u));

    /*
     * Drain every queued snapshot in one pass: reads are O_NONBLOCK, so the
     * loop stops at the first EAGAIN. Every DISTINCT transition (press,
     * chord change, mod change, release) is appended to the serve queue, so
     * a reader that was away while this burst happened replays the whole
     * sequence instead of collapsing it into the newest snapshot.
     */
    bool failed = false;
    bool got_state = false;
    uint8_t buf[KEYB_DRAIN_SIZE];
    while(true) {
        int res = read(hid, buf, sizeof(buf));
        if (res >= HID_KEYBOARD_REPORT_SIZE) {
            /* Mask IPC only over the shared-queue/state update itself: the
               outbound read above may block behind usbhostd/rootfs I/O and
               disabling IPC across it parks every consumer request. */
            ipc_disable();
            got_state = true;
            /* each report is a full snapshot: mod, reserved, keycodes */
            for (int off = 0; off + HID_KEYBOARD_REPORT_SIZE <= res;
                    off += HID_KEYBOARD_REPORT_SIZE) {
                uint8_t* rep = buf + off;
                uint8_t keys[MAX_KEY];
                int count = 0;
                for (int i = HID_KEYBOARD_FIRST_KEY_IDX; i < HID_KEYBOARD_REPORT_SIZE; i++) {
                    if (rep[i] != 0) {
                        keys[count++] = rep[i];
                    }
                }
                /* live held state (level re-served to caught-up readers) */
                _mod = rep[0];
                _key_count = count;
                memcpy(_keys, keys, sizeof(keys));

                /* append the transition unless it repeats the previous one
                   (keyboards repeat identical snapshots while a key is held,
                   and those must not enqueue a press per report) */
                kbd_snapshot_t s;
                s.mod = rep[0];
                s.count = count;
                memcpy(s.keys, keys, sizeof(keys));
                bool same = (s.count == _last_enq.count && s.mod == _last_enq.mod &&
                        memcmp(s.keys, _last_enq.keys, sizeof(keys)) == 0);
                /* mod-only flips while nothing is held render no bytes:
                   skip the unobservable noise */
                bool noise = (s.count == 0 && _last_enq.count == 0 && s.mod != 0);
                if (!same && !noise) {
                    if (_snap_count >= SNAP_QUEUE_MAX) {
                        slog("hidkeybd: queue full, dropped oldest\n");
                        memmove(_snap_q, _snap_q + 1,
                                (SNAP_QUEUE_MAX - 1) * sizeof(kbd_snapshot_t));
                        _snap_count = SNAP_QUEUE_MAX - 1;
                    }
                    _snap_q[_snap_count++] = s;
                    _last_enq = s;
                }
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
     * IPC stays enabled through the post-drain bookkeeping so consumers
     * are not parked while we are running; mask only the short sections
     * that allocate (dev_cmd) or mutate the shared serve queue.
     */
    _last_pass_ms = kernel_tic_ms(0);
    _last_pass_had_report = got_state && !failed;

    if (failed) {
        ipc_disable();
        close(hid);
        hid = -1;
        memset(&_hid_info, 0, sizeof(fsinfo_t));
        /* the upstream is gone (btd/usbhostd restarted): whatever it last
           showed as held is released, and the consumer must see that too */
        _dev_connected = false;
        if (_key_count > 0) {
            kbd_snapshot_t s = { 0 };
            if (_snap_count >= SNAP_QUEUE_MAX) {
                memmove(_snap_q, _snap_q + 1,
                        (SNAP_QUEUE_MAX - 1) * sizeof(kbd_snapshot_t));
                _snap_count = SNAP_QUEUE_MAX - 1;
            }
            _snap_q[_snap_count++] = s;
            _last_enq = s;
        }
        _key_count = 0;
        _mod = 0;
        if (_snap_count > 0) {
            vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
        }
        ipc_enable();
        usleep(HID_CONNECT_SLEEP_US);
        return 0;
    }

    /* a drained report proves a real keyboard is attached upstream */
    if (got_state)
        _dev_connected = true;

    /* BT mode: keep the HID session attach attempt going while no session
       is up (a BT keyboard asleep at boot, or paired after the daemon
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
            /* btd's hid_state is authoritative for the BT link: a session
               that dropped clears the connection unless a report this very
               pass already proved it up */
            _dev_connected = session_up || got_state;
            if (!session_up) {
                /*
                 * No link, so nothing can be held: a snapshot left over from
                 * a keyboard that dropped mid-press would otherwise keep
                 * /dev/keyb0 readable forever and the consumer (keyb.c under
                 * xim_none) auto-repeating a key nobody is pressing. btd
                 * synthesizes the release on teardown; this is the backstop
                 * for a release that never reached us. Queued transitions are
                 * left alone: they are real keystrokes and clear on one read.
                 */
                if (_key_count > 0) {
                    _key_count = 0;
                    _mod = 0;
                    kbd_snapshot_t s = { 0 };
                    if (_snap_count >= SNAP_QUEUE_MAX) {
                        memmove(_snap_q, _snap_q + 1,
                                (SNAP_QUEUE_MAX - 1) * sizeof(kbd_snapshot_t));
                        _snap_count = SNAP_QUEUE_MAX - 1;
                    }
                    _snap_q[_snap_count++] = s;
                    _last_enq = s;
                }
                bt_try_attach_hid();
            }
            ipc_enable();
        }
    }
    else {
        /* USB mode: poll usbhostd for real keyboard presence. An unplug
           leaves our subscriber fd open and reads just return EAGAIN, so
           the report stream alone can never distinguish a removed keyboard
           from an idle one; kbd_state can. A NULL reply (transient IPC
           miss) is ignored so it cannot falsely clear the connection. */
        static uint64_t last_kbd_ms = 0;
        uint64_t nowk = kernel_tic_ms(0);
        if (nowk - last_kbd_ms >= USB_KBD_POLL_MS) {
            last_kbd_ms = nowk;
            ipc_disable();
            char* st = dev_cmd(_dev_point, "kbd_state");
            if (st != NULL) {
                bool kbd = strstr(st, "keyboard=1") != NULL;
                free(st);
                _dev_connected = kbd || got_state;
            }
            ipc_enable();
        }
    }

    /*
     * Level-triggered wakeup: re-assert VFS_EVT_RD whenever a queued
     * transition is pending or keys are still held, not only on the edge
     * when a new report arrives. /dev/keyb0 readers see held keys as a
     * continuously readable stream (keyb_check_poll_events reports RD while
     * _key_count > 0); if the only edge they were woken by got consumed
     * while keys remain held, they could sleep with data still visible.
     * Re-asserting on every pass where keys are held keeps them fed - at the
     * bounded hid_wait_report() cadence, not a busy loop. A queued snapshot
     * wakes the reader too: it is the only signal that a press/release burst
     * produced transitions the reader has not consumed yet.
     */
    if(_snap_count > 0 || _key_count > 0) {
        vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
    }
    return 0;
}

/*
 * Textual status query served on the device node (dev_cmd). "state" reports
 * whether a physical keyboard is currently attached upstream, so xserverd
 * can decide whether the on-screen XIM should stay hidden. The reply is a
 * malloc'd string the vdevice framework frees; connected=1 means attached.
 */
static char* keyb_dev_cmd(vdevice_t* dev, int from_pid, int argc, char** argv, void* p) {
    (void)dev;
    (void)from_pid;
    (void)p;

    if (argc <= 0 || strcmp(argv[0], "state") != 0)
        return NULL;

    char* ret = (char*)malloc(40);
    if (ret == NULL)
        return NULL;
    snprintf(ret, 40, "connected=%d mode=%s\n",
            _dev_connected ? 1 : 0, _bt_mode ? "bt" : "usb");
    return ret;
}

int main(int argc, char** argv) {
    const char* mnt_point = argc > 1 ? argv[1]: "/dev/keyb0";
    if (argc > 2) {
        _dev_point = argv[2];
    }
    /* argv[3] == "bt": the upstream is btd (e.g. /dev/bt0), run in BT mode */
    if (argc > 3 && strcmp(argv[3], "bt") == 0) {
        _bt_mode = true;
    }

    vdevice_t dev;
    memset(&dev, 0, sizeof(vdevice_t));
    strcpy(dev.desc, "keyb");
    dev.read = keyb_read;
    dev.loop_step = loop;
    dev.check_poll_events = keyb_check_poll_events;
    dev.cmd = keyb_dev_cmd;

    device_run(&dev, mnt_point, FS_TYPE_CHAR, 0444, false);
    return 0;
}
