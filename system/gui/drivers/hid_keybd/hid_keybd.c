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
 * keyboard presence. This is what lets a removed keyboard be noticed (and
 * a present-but-idle one be reported connected). 500ms keeps the cost at
 * ~2 wakeups/sec, far below the per-report polling this driver replaced.
 */
#define USB_KBD_WAIT_US 500000u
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
 * Cap the drain/wakeup pass rate at 250Hz: gaming keyboards report at up
 * to 1000Hz, and without pacing every report would wake the loop for a
 * full drain pass. Pacing is lossless here - every report is a complete
 * state snapshot and the drain keeps only the newest one anyway, so
 * coalescing passes changes nothing the reader could observe. 4ms keeps
 * key latency low on a 1ms-report keyboard while bounding loop wakeups.
 * The keys-held repeat stream runs at the slower HID_WAIT_FALLBACK_US
 * cadence and is unaffected.
 */
#define KEYB_PASS_MS 4u

static int hid = -1;
static const char* _dev_point = "/dev/usb0";
static bool _bt_mode = false;
/* cached fsinfo of the open /dev/usb0 fd: node id and mount pid stay stable
   for the whole mount, so the wait path does not pay a VFS_GET_BY_FD IPC */
static fsinfo_t _hid_info;

/* current held-key state, refreshed by each HID report snapshot */
static uint8_t _mod = 0;
static uint8_t _keys[MAX_KEY];
static int _key_count = 0;
/*
 * Transient ("tap") keys. One drain pass spans several HID snapshots, and a
 * key pressed AND released inside that burst is already gone from the newest
 * snapshot. Exposing only the newest snapshot drops it entirely: /dev/keyb0
 * reports no held key, so keyb_check_poll_events() never signals RD, the
 * consumer's blocking read is never woken, and keyb.c's diff never sees the
 * press -- the whole keystroke is lost (fast taps, and every key of a quick
 * multi-key burst). Latch such keys here and expose them on exactly ONE read
 * so the consumer diffs a clean press; its release follows on the next key,
 * exactly like a normally-held key's deferred release.
 */
static uint8_t _tap_keys[MAX_KEY];
static uint8_t _tap_mods[MAX_KEY];
static int _tap_count = 0;
/*
 * Full-release latch (mirrors hid_joystickd). keyb.c diffs CONSECUTIVE reads
 * and only emits a key RELEASE once it observes a snapshot where that key is
 * absent. When the last held key goes up _key_count drops to 0; if keyb_read
 * then returns VFS_ERR_RETRY the blocking reader (xim_none) parks and never
 * observes the empty snapshot, so the final RELEASE never reaches X and
 * xim_none's shift/ctrl latch stays set until an unrelated key forces a diff.
 * Set this on the active->idle transition and serve exactly ONE empty
 * (0-length) read so keyb.c emits the deferred release, then park again.
 */
static bool _release_pending = false;
/* timestamp of the last drain pass, for the KEYB_PASS_MS rate cap */
static uint64_t _last_pass_ms = 0;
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

/* Produce the byte stream for the currently-held snapshot.
 *
 * IMPORTANT: this must return >0 bytes whenever keyb_check_poll_events()
 * reports VFS_EVT_RD, otherwise a blocking reader of /dev/keyb0 enters a
 * vfsd sticky-event busy-spin (vfs_block returns immediately because the
 * RD bit is sticky, but read returns VFS_ERR_RETRY -> EAGAIN -> loop).
 *
 * Aligned with machine.virt keybd: when getKeyChar() cannot map a held
 * HID keycode (e.g. CapsLock, F-keys, Del, Home/End/PgUp/PgDn, media
 * keys, or any keycode >= sizeof(downMap)), fall back to emitting the
 * raw HID keycode so the consumer sees *something* and the read/poll
 * contract stays consistent.
 */
static int get_key_code(char *buf, int size) {
    int num = 0;
    for (int i = 0; i < _key_count && num < size; i++) {
        uint8_t c = getKeyChar(_mod, _keys[i]);
        if (c != 0) {
            buf[num++] = (char)c;
        } else {
            /* unmapped keycode: pass through raw so poll/read stay
               consistent (matches machine.virt keybd behavior) */
            buf[num++] = (char)_keys[i];
        }
    }
    /* Expose each latched transient tap once, then drop it: the next read
       shows it gone, so keyb.c turns the appear/disappear into a press then
       a (deferred) release instead of never seeing the press at all. */
    if (_tap_count > 0) {
        for (int i = 0; i < _tap_count && num < size; i++) {
            uint8_t c = getKeyChar(_tap_mods[i], _tap_keys[i]);
            if (c != 0) {
                buf[num++] = (char)c;
            } else {
                buf[num++] = (char)_tap_keys[i];
            }
        }
        _tap_count = 0;
    }
    return num;
}

static int keyb_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node, 
        void* buf, int size, off_t offset, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)offset;
    (void)p;
    (void)node;

    int num = get_key_code(buf, size);
    if (num > 0) {
        /* a transient tap served with nothing held leaves the consumer in
           the same spot as a full release: it must see one empty snapshot
           next, or the tap stays in HOLD until an unrelated key is pressed */
        if (_key_count == 0) {
            _release_pending = true;
        }
        return num;
    }
    /* idle: hand the blocking consumer ONE empty snapshot after a full
       release so keyb.c can emit the deferred RELEASE, then park again */
    if (_release_pending) {
        _release_pending = false;
        return 0;
    }
    return VFS_ERR_RETRY;
}

static uint32_t keyb_check_poll_events(vdevice_t* dev, int fd, int from_pid, fsinfo_t* node, void* p) {
    (void)dev;
    (void)fd;
    (void)from_pid;
    (void)node;
    (void)p;

    return (_key_count > 0 || _tap_count > 0 || _release_pending) ?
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
    fd = open(_dev_point, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        return false;
    }
    if (set_report_id(fd, 2) != 0) {
        close(fd);
        return false;
    }
    if (vfs_get_by_fd(fd, &_hid_info) != 0 || _hid_info.node == 0) {
        close(fd);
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
    hid_wait_report();

    /*
     * Rate cap: never run a drain pass sooner than KEYB_PASS_MS after the
     * previous one, so a 1000Hz keyboard cannot drive the loop above 100Hz.
     * Reports arriving during this paced sleep queue up on /dev/usb0 (the
     * edge wakeup is latched, so the next hid_wait_report() returns at
     * once). Batching is safe because the drain below keeps the newest held
     * snapshot AND latches every key touched during the burst, so a press
     * that was already released inside the batch is still delivered. The
     * keys-held path already sleeps 20ms in hid_wait_report(), so this is
     * a no-op there and only bites on the idle/edge-driven path.
     */
    uint64_t now = kernel_tic_ms(0);
    uint64_t next = _last_pass_ms + KEYB_PASS_MS;
    if (now < next)
        usleep((uint32_t)((next - now) * 1000u));

    /*
     * Drain every queued snapshot in one pass: reads are O_NONBLOCK, so the
     * loop stops at the first EAGAIN. The LAST snapshot is the current held
     * state; the union of all snapshots in the burst feeds the transient-tap
     * latch below so a quick press/release is not collapsed away.
     */
    ipc_disable();
    bool failed = false;
    bool got_state = false;
    int prev_key_count = _key_count;
    /* union of every keycode seen across this burst, with the modifier it was
       pressed under, so a key released before the newest snapshot is kept */
    uint8_t burst_keys[MAX_KEY];
    uint8_t burst_mods[MAX_KEY];
    int burst_count = 0;
    uint8_t buf[KEYB_DRAIN_SIZE];
    while(true) {
        int res = read(hid, buf, sizeof(buf));
        if (res >= HID_KEYBOARD_REPORT_SIZE) {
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
                _mod = rep[0];
                _key_count = count;
                memcpy(_keys, keys, sizeof(keys));
                for (int i = 0; i < count && burst_count < MAX_KEY; i++) {
                    bool dup = false;
                    for (int j = 0; j < burst_count; j++) {
                        if (burst_keys[j] == keys[i]) {
                            dup = true;
                            break;
                        }
                    }
                    if (!dup) {
                        burst_keys[burst_count] = keys[i];
                        burst_mods[burst_count] = rep[0];
                        burst_count++;
                    }
                }
            }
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
    ipc_enable();
    _last_pass_ms = kernel_tic_ms(0);

    /*
     * Latch the burst's transient taps: keys that were pressed at some point
     * but are absent from the newest held snapshot. Only replace a still
     * pending latch when this burst actually produced taps, so a later empty
     * drain cannot clear a tap the consumer has not read yet.
     */
    if (!failed && burst_count > 0) {
        uint8_t taps[MAX_KEY];
        uint8_t tap_mods[MAX_KEY];
        int n = 0;
        for (int i = 0; i < burst_count && n < MAX_KEY; i++) {
            bool held = false;
            for (int j = 0; j < _key_count; j++) {
                if (_keys[j] == burst_keys[i]) {
                    held = true;
                    break;
                }
            }
            if (!held) {
                taps[n] = burst_keys[i];
                tap_mods[n] = burst_mods[i];
                n++;
            }
        }
        if (n > 0) {
            memcpy(_tap_keys, taps, sizeof(taps));
            memcpy(_tap_mods, tap_mods, sizeof(tap_mods));
            _tap_count = n;
        }
    }

    if (failed) {
        close(hid);
        hid = -1;
        memset(&_hid_info, 0, sizeof(fsinfo_t));
        /* the upstream is gone (btd/usbhostd restarted): whatever it last
           showed as held is released, and the consumer must see that too */
        _dev_connected = false;
        if (_key_count > 0) {
            _release_pending = true;
        }
        _key_count = 0;
        _mod = 0;
        _tap_count = 0;
        if (_release_pending) {
            vfs_wakeup(dev->mnt_info.node, VFS_EVT_RD);
        }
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
                 * for a release that never reached us. A latched tap is left
                 * alone: it is a real keystroke and clears itself on one read.
                 */
                if (_key_count > 0) {
                    _key_count = 0;
                    _mod = 0;
                    _release_pending = true;
                }
                bt_try_attach_hid();
            }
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
            char* st = dev_cmd(_dev_point, "kbd_state");
            if (st != NULL) {
                bool kbd = strstr(st, "keyboard=1") != NULL;
                free(st);
                _dev_connected = kbd || got_state;
            }
        }
    }

    /* full release (had keys, now none): latch so the next idle read serves
       one empty snapshot and the diffing consumer emits the deferred RELEASE */
    if (got_state && prev_key_count > 0 && _key_count == 0) {
        _release_pending = true;
    }

    /*
     * Level-triggered wakeup: re-assert VFS_EVT_RD whenever keys are still
     * held, not only on the edge when a new report arrives. /dev/keyb0
     * readers see held keys as a continuously readable stream
     * (keyb_check_poll_events reports RD while _key_count > 0); if the only
     * edge they were woken by got consumed while keys remain held, they
     * could sleep with data still visible. Re-asserting on every pass where
     * keys are held keeps them fed - at the bounded hid_wait_report()
     * cadence, not a busy loop. A pending transient tap wakes the reader too:
     * it is the only signal that a press/release burst produced a keystroke,
     * and without it a blocked reader would sleep straight through the tap.
     * So does a pending full release: it is the only way the reader ever
     * observes the empty snapshot that closes out the last held key.
     */
    if(_key_count > 0 || _tap_count > 0 || _release_pending) {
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
