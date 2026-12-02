#define _GNU_SOURCE /* for F_SETSIG */
#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <sys/errno.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <poll.h>
#include <pthread.h>
#include <ewoksys/proto.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/devcmd.h>
#include <ewoksys/netdev.h>

#include "platform.h"

#include "stack/util.h"
#include "stack/net.h"
#include "stack/ether.h"
#include "stack/ip.h"
#include "stack/arp.h"

#include "stack/ether_tap.h"


#define ETHER_TAP_IRQ (2)
#define ETHER_TAP_DRAIN_BURST 256
#define ETHER_TAP_MAC_WAIT_MS 30000

/*
 * TX batching: frames are coalesced as [u16 len][frame] entries and pushed to
 * the device with a single write() IPC (parsed by the wlan driver's net_write).
 * A 32KB socket write bursts ~22 TCP segments; without coalescing each segment
 * costs one vfsd+driver IPC round trip, capping throughput near ~700 frames/s.
 * Batch cap stays under the driver's TX watermark band (64 slots on wl0) so an
 * admitted batch is guaranteed to enqueue atomically (single writer + the DPC
 * only drains, so queue depth cannot grow between admission and push).
 */
#define ETHER_TAP_BATCH_MAX_FRAMES 16
#define ETHER_TAP_FRAME_MAX NETDEV_FRAME_MAX
#define ETHER_TAP_BATCH_BUF_SIZE (ETHER_TAP_BATCH_MAX_FRAMES * (2 + ETHER_TAP_FRAME_MAX))
/*
 * How long to wait for POLLOUT before giving up on a write() and letting TCP
 * retransmit. This must exceed the underlying device's transient TX-backpressure
 * window, not just its typical latency.
 *
 * On raspix/raspi5 the wl0 SDIO driver returns VFS_ERR_RETRY (EAGAIN) while its
 * firmware TX credit window is momentarily exhausted (see brcm.c txctl_ok /
 * "wtx: ... cstall/brk"). Those stalls are backpressure, not loss: the frame is
 * NOT enqueued, so nothing is dropped, and the driver raises VFS_EVT_WR the
 * instant it drains a frame — so this poll returns early whenever real progress
 * happens. The full timeout is only consumed during a genuine no-grant stall.
 *
 * The driver bounds worst-case starvation to 500ms (its credit "breakthrough"),
 * and on-device wtx logs show these stalls almost always resolve well under that
 * (brk=0). A 50ms ceiling was shorter than the stall, so every transient credit
 * stall during an upload turned into a "device transmit failure" + retransmit,
 * and the retransmit re-competed for the same scarce credits — amplifying the
 * stall. 200ms rides the observed stalls while still bounding head-of-line
 * delay for other flows sharing tap->lock, and POLLERR/POLLHUP below still
 * fast-fails a truly dead link.
 */
#define ETHER_TAP_TX_WAIT_MS 200
/*
 * Cap on "device advertised POLLOUT, we rewrote, and write() STILL returned
 * EAGAIN" retries inside a single ether_tap_write_batch_once() call.
 *
 * The POLLOUT-driven `continue` is the normal backpressure path: the device
 * was momentarily full, drained, signalled writable, and the rewrite succeeds
 * -- legitimately within one or two passes. But a WiFi link whose association
 * failed (wrong password / handshake rejected) can present a contradictory,
 * sustained state: wland advertises VFS_EVT_WR from brcm_tx_writable() while
 * net_write()/brcm_send() keeps rejecting the frame with VFS_ERR_RETRY, so
 * poll() returns POLLOUT immediately on every pass and write() returns EAGAIN
 * on every pass. With no bound that is a zero-sleep write->EAGAIN->poll->
 * POLLOUT->write livelock pinning netd at 100% CPU. Bailing out after a few
 * no-progress passes reports TX_AGAIN: the batch is retained and retried on a
 * later intr_step() round, whose adaptive sleep then backs off instead of
 * hot-spinning.
 */
#define ETHER_TAP_TX_WR_RETRY_MAX 4
struct ether_tap {
    char name[IFNAMSIZ];
    int fd;
    unsigned int irq;
    pthread_mutex_t lock;
    uint8_t *batch;      /* coalesced TX frames: [u16 len][frame]... */
    uint8_t batch_single[2 + ETHER_TAP_FRAME_MAX]; /* no-batch fallback */
    size_t batch_len;
    int batch_frames;
    uint8_t *rx_batch;
    size_t rx_len, rx_pos;
    int rx_batched;
    /* NETDEV_LINK_QUERY: last generation the stack announced itself on;
     * -1 while the device does not implement the query. */
    int link_gen;
    /* Device server pid, resolved once per open so the 1 Hz link poll is
     * a single IPC to the device and never a vfsd name lookup. */
    int dev_pid;
    /* TEMP-STALL-TRACE: counters only, no per-event logging (hot-path SD
     * writes wedged the board once). batch_since_ms marks when the current
     * retained batch first became non-empty; exported via devcmd stat. */
    uint32_t batch_since_ms;
    uint32_t flush_tries;
    uint32_t flush_congested;
    uint32_t flush_hardfail;
};

#define PRIV(x) ((struct ether_tap *)x->priv)

/*
 * Link-generation poll (1 Hz, main thread via the net timer). The IP layer
 * announces its binding once, when the address is configured (ip.c ->
 * arp_announce). A WLAN link that drops and re-associates later - possibly
 * on a different AP/mesh node - leaves netd none the wiser, and until this
 * station transmits something the LAN keeps delivering to its old location:
 * the board is "up" but nobody can reach it. Re-announce on every generation
 * change; the device reports 0 until the link has come up once, so a static
 * address configured before the first association is announced as well.
 */
static struct net_device *link_dev;

/*
 * Periodic gratuitous ARP keepalive. The link-generation re-announce above
 * only fires when the WLAN link drops and returns; on a link that stays up
 * the peers' ARP caches still age out while the board is idle (macOS drops
 * an unused entry after ~20 minutes). The peer then resolves us with a
 * broadcast ARP request, and if that round fails the board is unreachable
 * until it happens to transmit again - exactly the "idle, then nobody can
 * ping us, but our own ping fixes it" report. Refresh the binding on a slow
 * timer so a quiet board never depends on the peer's next resolution
 * succeeding. Best effort: a congested TX ring just skips this round.
 */
#define ETHER_TAP_ARP_KEEPALIVE_S 60
static struct net_device *arp_dev;

static void
ether_tap_arp_timer(void)
{
    struct net_device *dev = arp_dev;
    struct ether_tap *tap;
    struct net_iface *iface;

    if (!dev)
        return;
    tap = PRIV(dev);
    if (tap->fd < 0)
        return;
    iface = net_device_get_iface(dev, NET_IFACE_FAMILY_IP);
    if (!iface || ((struct ip_iface *)iface)->unicast == IP_ADDR_ANY)
        return;
    arp_announce(iface);
}

static int
ether_tap_link_query(struct ether_tap *tap, int *gen)
{
    proto_t out;
    int ok;

    if (tap->dev_pid < 0) {
        tap->dev_pid = dev_get_pid(tap->name);
        if (tap->dev_pid < 0)
            return -1;
    }
    PF->init(&out);
    ok = dev_cntl_by_pid(tap->dev_pid, NETDEV_LINK_QUERY, NULL, &out) == 0 &&
         out.size == 8;
    if (ok)
        *gen = proto_read_int(&out);
    PF->clear(&out);
    return ok ? 0 : -1;
}

static void
ether_tap_link_timer(void)
{
    struct net_device *dev = link_dev;
    struct ether_tap *tap;
    struct net_iface *iface;
    int gen;

    if (!dev)
        return;
    tap = PRIV(dev);
    if (tap->fd < 0 || tap->link_gen < 0)
        return;
    if (ether_tap_link_query(tap, &gen) != 0 || gen == tap->link_gen)
        return;
    iface = net_device_get_iface(dev, NET_IFACE_FAMILY_IP);
    /* No address yet: ip.c announces when one is configured. A failed send
     * (TX ring still waking up) keeps the old generation so the next tick
     * retries instead of losing the announcement. */
    if (!iface || ((struct ip_iface *)iface)->unicast == IP_ADDR_ANY) {
        tap->link_gen = gen;
        return;
    }
    if (arp_announce(iface) != 0)
        return;
    slog("netd: link generation %d -> %d on %s, address re-announced\n",
         tap->link_gen, gen, tap->name);
    tap->link_gen = gen;
}

static void
ether_tap_rx_negotiate(struct ether_tap *tap)
{
    proto_t out;
    tap->rx_len = tap->rx_pos = 0;
    tap->rx_batched = 0;
    PF->init(&out);
    if (dev_cntl(tap->name, NETDEV_RX_BATCH_QUERY, NULL, &out) == 0 &&
        out.size == 8 && proto_read_int(&out) == NETDEV_RX_BATCH_V1) {
        if (!tap->rx_batch)
            tap->rx_batch = memory_alloc(NETDEV_RX_BATCH_BYTES);
        tap->rx_batched = tap->rx_batch != NULL;
    }
    PF->clear(&out);
}

static int
ether_tap_reopen_locked(struct ether_tap *tap)
{
    if (tap->fd >= 0) {
        close(tap->fd);
    }
    tap->fd = open(tap->name, O_RDWR | O_NONBLOCK);
    intr_set_poll_fd(tap->fd);
    /* the device may have been restarted under a new pid */
    tap->dev_pid = -1;
    ether_tap_rx_negotiate(tap);
    return tap->fd >= 0 ? 0 : -1;
}

static int
ether_tap_addr(struct net_device *dev) {
    struct ether_tap *tap;
    tap = PRIV(dev);
    proto_t  out;
    uint8_t mac[ETHER_ADDR_LEN];
    uint64_t deadline = kernel_tic_ms(0) + ETHER_TAP_MAC_WAIT_MS;
    unsigned warned = 0;

    for (;;) {
        int ret;
        PF->init(&out);
        ret = dev_cntl (tap->name, 0, NULL, &out);
        memset(mac, 0, sizeof(mac));
        if(ret == 0 && proto_read_to(&out, mac, sizeof(mac)) == sizeof(mac) &&
           memcmp(mac, ETHER_ADDR_ANY, sizeof(mac)) != 0){
            memcpy(dev->addr, mac, sizeof(mac));
            PF->clear(&out);
            return 0;
        }
        PF->clear(&out);
        if (!warned) {
            slog("netd: waiting for valid MAC on %s\n", tap->name);
            warned = 1;
        }
        if (kernel_tic_ms(0) >= deadline) {
            slog("netd: timed out waiting for MAC on %s\n", tap->name);
            return -1;
        }
        usleep(10000);
    }
}

static int
ether_tap_open(struct net_device *dev)
{
    struct ether_tap *tap;

    tap = PRIV(dev);
    tap->fd = open(tap->name, O_RDWR | O_NONBLOCK);
    if (tap->fd < 0) {
        slog("open: %s, dev=%s", strerror(errno), dev->name);
        return -1;
    }
    intr_set_poll_fd(tap->fd);
 
    if (memcmp(dev->addr, ETHER_ADDR_ANY, ETHER_ADDR_LEN) == 0) {
        if (ether_tap_addr(dev) == -1) {
            errorf("ether_tap_addr() failure, dev=%s", dev->name);
            close(tap->fd);
            return -1;
        }
    }

    pthread_mutex_init(&tap->lock, NULL);
    ether_tap_rx_negotiate(tap);
    /* Baseline 0, not the current value: a link that is already up when the
     * device opens still gets one announcement from the first timer tick,
     * covering an address configured before the device could transmit. */
    {
        int gen;
        tap->link_gen = ether_tap_link_query(tap, &gen) == 0 ? 0 : -1;
    }
    return 0;
};

static int
ether_tap_close(struct net_device *dev)
{
    struct ether_tap *tap = PRIV(dev);
    close(tap->fd);
    memory_free(tap->rx_batch);
    tap->rx_batch = NULL;
    tap->rx_len = tap->rx_pos = 0;
    tap->rx_batched = 0;
    return 0;
}

/*
 * One write() attempt of the current batch content. Returns the number of
 * bytes accepted (0 or more), -1 on a hard fd error (reopen already tried),
 * or NET_DEVICE_TX_AGAIN when the device stayed congested for the whole
 * ETHER_TAP_TX_WAIT_MS window. Caller must hold tap->lock.
 *
 * nowait: make a single write() attempt and report congestion immediately
 * instead of parking on POLLOUT. The receive path needs this -- it flushes
 * the window-update ACK from an IPC worker, and holding tap->lock across a
 * 200ms POLLOUT park would block the main thread's ether_tap_isr() from
 * draining inbound frames, i.e. a download could freeze RX. A batch left
 * behind by a nowait flush simply rides the next flush.
 */
static ssize_t
ether_tap_write_batch_once(struct ether_tap *tap, uint8_t *buf, size_t len, int nowait)
{
    int ret;
    struct pollfd pfd;
    int wr_retries = 0;

    for (;;) {
        ret = write(tap->fd, buf, len);
        if (ret >= 0) {
            return ret;
        }
        if (errno == EINTR) {
            continue;
        }
        if (errno == EAGAIN) {
            if (nowait) {
                return NET_DEVICE_TX_AGAIN;
            }
            /*
             * /dev/wl0 uses VFS_ERR_RETRY to signal software-TX congestion.
             * Waiting for POLLOUT preserves backpressure and keeps TCP from
             * treating a temporary queue-full condition as a hard link error.
             */
            pfd.fd = tap->fd;
            pfd.events = POLLOUT;
            pfd.revents = 0;
            if (poll(&pfd, 1, ETHER_TAP_TX_WAIT_MS) > 0 &&
                (pfd.revents & (POLLOUT | POLLERR | POLLHUP | POLLNVAL)) == POLLOUT) {
                /*
                 * Writable was advertised, so retry -- but only a bounded
                 * number of times. A link that reports POLLOUT yet rejects
                 * every write (failed WiFi association) would otherwise spin
                 * here forever with no sleep; see ETHER_TAP_TX_WR_RETRY_MAX.
                 */
                if (++wr_retries >= ETHER_TAP_TX_WR_RETRY_MAX) {
                    return NET_DEVICE_TX_AGAIN;
                }
                continue;
            }
            /*
             * POLLOUT never arrived within the window. A POLLERR/HUP/NVAL means
             * the fd/link went bad -> hard failure (-1). A plain timeout is
             * transient TX-credit backpressure or a not-yet-associated link
             * (typical for early ARP/DHCP/broadcast frames): report TX_AGAIN so
             * net_device_output() logs it silently and the upper layer retries.
             */
            return (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) ?
                  -1 : NET_DEVICE_TX_AGAIN;
        }
        /*
         * Reopen only on hard fd failures (e.g. EBADF). Congestion already
         * went through the POLLOUT wait above; reopening does not create TX
         * room and only helps when the fd itself has gone bad.
         */
        if (ether_tap_reopen_locked(tap) == 0) {
            ret = write(tap->fd, buf, len);
        }
        return ret >= 0 ? ret : -1;
    }
}

/*
 * Flush coalesced frames to the device. Batched content survives transient
 * congestion (TX_AGAIN) and is retried by the next flush; frames are never
 * dropped here. Caller must hold tap->lock.
 */
static int
ether_tap_flush_locked(struct ether_tap *tap, int nowait)
{
    while (tap->batch_len > 0) {
        ssize_t n = ether_tap_write_batch_once(tap, tap->batch, tap->batch_len, nowait);
        tap->flush_tries++; /* TEMP-STALL-TRACE */
        if (n <= 0) {
            /* TEMP-STALL-TRACE: -1 hard fd error vs -2 (TX_AGAIN) congestion */
            if (n == -1)
                tap->flush_hardfail++;
            else
                tap->flush_congested++;
            return (int)n; /* -1 or NET_DEVICE_TX_AGAIN: batch retained */
        }
        if ((size_t)n < tap->batch_len) {
            memmove(tap->batch, tap->batch + n, tap->batch_len - n);
        }
        tap->batch_len -= n;
    }
    tap->batch_frames = 0;
    tap->batch_since_ms = 0; /* TEMP-STALL-TRACE: batch fully drained */
    return 0;
}

static int
ether_tap_flush(struct net_device *dev)
{
    struct ether_tap *tap = PRIV(dev);
    int ret;

    mutex_lock(&tap->lock);
    ret = (tap->batch_len == 0) ? 0 : ether_tap_flush_locked(tap, 0);
    mutex_unlock(&tap->lock);
    return ret;
}

/*
 * Non-blocking variant for the receive path: push a pending window-update
 * ACK out now, but never park on POLLOUT and never wait for the lock.
 *
 * trylock because the whole point is to avoid queueing behind a blocking
 * writer. If another thread already owns the tap (a bulk writer mid-batch,
 * or the main thread draining RX) the ACK rides that owner's flush or the
 * next intr_step() round -- both are within one cadence period.
 */
static int
ether_tap_tryflush(struct net_device *dev)
{
    struct ether_tap *tap = PRIV(dev);
    int ret;

    if (pthread_mutex_trylock(&tap->lock) != 0)
        return 0;
    ret = (tap->batch_len == 0) ? 0 : ether_tap_flush_locked(tap, 1);
    pthread_mutex_unlock(&tap->lock);
    return ret;
}

static ssize_t
ether_tap_write(struct net_device *dev, const uint8_t *frame, size_t flen)
{
    struct ether_tap *tap = PRIV(dev);
    int ret;
    TRACE();

    if (flen == 0 || flen > ETHER_TAP_FRAME_MAX) {
        return -1;
    }
    if (tap->batch == NULL) {
        /* batching unavailable (alloc failed): frame it on the stack and
           write directly (the device still expects [u16 len][frame]) */
        uint8_t single[2 + ETHER_TAP_FRAME_MAX];
        single[0] = (uint8_t)(flen & 0xff);
        single[1] = (uint8_t)((flen >> 8) & 0xff);
        memcpy(single + 2, frame, flen);
        mutex_lock(&tap->lock);
        memcpy(tap->batch_single, single, 2 + flen);
        tap->batch_len = 2 + flen;
        ret = (int)ether_tap_write_batch_once(tap, tap->batch_single, 2 + flen, 0);
        tap->batch_len = 0;
        mutex_unlock(&tap->lock);
        TRACE();
        return (ret == (ssize_t)(2 + flen)) ? (ssize_t)flen :
               (ret > 0 ? NET_DEVICE_TX_AGAIN : ret);
    }

    mutex_lock(&tap->lock);
    /*
     * Capacity guard: a previous non-blocking flush can leave the batch full
     * while the device is TX-congested. Make room WITHOUT blocking; if the
     * device still will not take it, report TX_AGAIN so tcp_output retains the
     * segment in its retransmit queue (it is re-sent from there, and the batch
     * rides the next intr_step() flush). Never park here and never append past
     * ETHER_TAP_BATCH_BUF_SIZE: the old blocking batch-full flush held
     * tap->lock across the full ETHER_TAP_TX_WAIT_MS * ETHER_TAP_TX_WR_RETRY_MAX
     * (~800ms) POLLOUT park, and the main thread's inbound RX drain
     * (ether_tap_read, trylock) failed for that whole window. The peer's ACKs
     * then piled in the wl0 RX queue, overflowed and were dropped, so snd.una
     * never advanced and the send window collapsed -- sshd's write stayed
     * EAGAIN until the client happened to send something (the raspi5 "output
     * stalls halfway until I type" bug). A nowait flush bounds the tap->lock
     * hold to a single write() attempt, so RX is drained every round.
     */
    if (tap->batch_len + 2 + flen > ETHER_TAP_BATCH_BUF_SIZE) {
        ether_tap_flush_locked(tap, 1);
        if (tap->batch_len + 2 + flen > ETHER_TAP_BATCH_BUF_SIZE) {
            mutex_unlock(&tap->lock);
            TRACE();
            return NET_DEVICE_TX_AGAIN;
        }
    }
    /* Append [u16 len][frame] to the batch */
    if (tap->batch_len == 0) {
        /* TEMP-STALL-TRACE: start of a new retained-batch lifetime */
        struct timeval now;
        gettimeofday(&now, NULL);
        tap->batch_since_ms = (uint32_t)(now.tv_sec * 1000 + now.tv_usec / 1000);
    }
    tap->batch[tap->batch_len] = (uint8_t)(flen & 0xff);
    tap->batch[tap->batch_len + 1] = (uint8_t)((flen >> 8) & 0xff);
    memcpy(tap->batch + tap->batch_len + 2, frame, flen);
    tap->batch_len += 2 + flen;
    tap->batch_frames++;

    if (tap->batch_frames >= ETHER_TAP_BATCH_MAX_FRAMES) {
        /*
         * Push a full batch promptly, but non-blocking: on congestion it is
         * retained and rides the next intr_step() flush instead of parking
         * here and starving the main thread's inbound RX drain. Report
         * TX_AGAIN so upper layers back off; the batch content is retained.
         */
        ret = ether_tap_flush_locked(tap, 1);
        mutex_unlock(&tap->lock);
        TRACE();
        return (ret == 0) ? (ssize_t)flen : ret;
    }
    mutex_unlock(&tap->lock);
    TRACE();
    return (ssize_t)flen;
}

int
ether_tap_transmit(struct net_device *dev, uint16_t type, const uint8_t *buf, size_t len, const void *dst)
{
    return ether_transmit_helper(dev, type, buf, len, dst, ether_tap_write);
}

static ssize_t
ether_tap_rx_read_locked(struct ether_tap *tap, uint8_t *buf, size_t size)
{
    if (!tap->rx_batched)
        return read(tap->fd, buf, size);

    if (tap->rx_pos == tap->rx_len) {
        fsinfo_t info;
        ssize_t n;
        tap->rx_len = tap->rx_pos = 0;
        errno = 0;
        if (vfs_get_by_fd(tap->fd, &info) != 0) {
            errno = EBADF;
            return -1;
        }
        /* Select the versioned format for this operation only. Legacy reads
         * and other readers keep receiving a single Ethernet frame. */
        n = dev_read(info.mount_pid, tap->fd, &info, NETDEV_RX_BATCH_OFFSET,
                     tap->rx_batch, NETDEV_RX_BATCH_BYTES);
        if (n == VFS_ERR_RETRY) {
            errno = EAGAIN;
            return -1;
        }
        if (n <= 0) {
            if (n < 0 && !errno)
                errno = EIO;
            return n;
        }
        if ((size_t)n > NETDEV_RX_BATCH_BYTES)
            goto malformed;
        /* Validate the whole response before delivering any of its frames. */
        size_t pos = 0;
        unsigned frames = 0;
        while (pos < (size_t)n) {
            if ((size_t)n - pos < 2 || ++frames > NETDEV_RX_BATCH_FRAMES)
                goto malformed;
            unsigned len = tap->rx_batch[pos] | ((unsigned)tap->rx_batch[pos+1] << 8);
            pos += 2;
            if (len < 14 || len > ETHER_TAP_FRAME_MAX || len > (size_t)n - pos)
                goto malformed;
            pos += len;
        }
        tap->rx_len = n;
    }

    unsigned len = tap->rx_batch[tap->rx_pos] | ((unsigned)tap->rx_batch[tap->rx_pos+1] << 8);
    if (len > size)
        goto malformed;
    memcpy(buf, tap->rx_batch + tap->rx_pos + 2, len);
    tap->rx_pos += len + 2;
    return len;

malformed:
    tap->rx_len = tap->rx_pos = 0;
    errno = EIO;
    return -1;
}

static ssize_t
ether_tap_read(struct net_device *dev, uint8_t *buf, size_t size)
{
    struct ether_tap *tap = PRIV(dev);
    ssize_t len;
    TRACE();
    /*
     * trylock, not mutex_lock: this runs on the main protocol thread's RX
     * drain. A bulk writer on an IPC worker can be inside ether_tap_write()'s
     * batch-full flush, holding tap->lock across a blocking ETHER_TAP_TX_WAIT_MS
     * POLLOUT park. Blocking here would freeze the whole main thread (timers,
     * task wakeups, further RX) behind that park -- exactly what the nowait
     * ether_tap_tryflush() path was introduced to avoid. If the lock is taken,
     * report "no data" (-1) and let intr_step() service the rest of its round
     * and retry next cadence; the frames stay queued in the device. The lock is
     * only held long across a bounded TX park, so RX is deferred, never lost.
     */
    if (pthread_mutex_trylock(&tap->lock) != 0) {
        TRACE();
        return -1;
    }
    len = ether_tap_rx_read_locked(tap, buf, size);
    if (len < 0 && errno != EAGAIN && errno != EINTR) {
        /*
         * tap_select() is only a hint from the device. Re-checking it here and
         * looping with usleep()/reopen amplified false-positive "pending"
         * reports into a hot fake-ready path. Retry only after hard fd errors.
         */
        if (ether_tap_reopen_locked(tap) == 0) {
            len = ether_tap_rx_read_locked(tap, buf, size);
        }
    }
    mutex_unlock(&tap->lock);
    TRACE();
    return len > 0 ? len : -1;
}

int tap_select(struct net_device *dev){
    struct ether_tap *tap = PRIV(dev);
    proto_t out;
    int ret = -1;
    int pending = 0;

    if (tap->fd < 0) {
        return 0;
    }

    if (pthread_mutex_trylock(&tap->lock) == 0) {
        int cached = tap->rx_pos < tap->rx_len;
        pthread_mutex_unlock(&tap->lock);
        if (cached)
            return 1;
    }

    PF->init(&out);
    ret = dev_cntl(tap->name, 1, NULL, &out);
    if (ret == 0) {
        pending = proto_read_int(&out);
    }
    PF->clear(&out);

    if (ret != 0 || pending <= 0) {
        return 0;
    }
    return pending;
}

static int
ether_tap_isr(unsigned int irq, void *id)
{
    struct net_device *dev = (struct net_device *)id;
    int drained = 0;
    int delivered = 0;
    int pending = tap_select(dev);
    int more_work = 0;

    /*
     * Nothing queued: skip the drain attempt entirely. Previously this ran a
     * speculative 32-frame budget even when the driver reported an empty
     * queue, which cost one read plus up to two extra tap_select() IPCs per
     * poll iteration for zero work — significant on raspix where every op is
     * a synchronous round-trip to the wlan driver. Queued frames are never
     * lost by waiting: they stay in the driver queue and are drained on the
     * next poll once tap_select() reports them.
     */
    if (pending <= 0) {
        return -1;
    }

    /*
     * wl0 reports its current software RX queue depth here, so when backlog
     * has already accumulated we should drain that backlog in the same wakeup
     * instead of stopping after a small fixed burst and letting the driver
     * queue stay near saturation. Keep the 256-frame floor for devices that
     * under-report or only return a boolean "ready" hint.
     */
    int budget = pending;
    if (budget < ETHER_TAP_DRAIN_BURST) {
        budget = ETHER_TAP_DRAIN_BURST;
    }
    /* Batched IPC can drain a large ring before TCP sees any of its data.
     * Yield to the protocol engine after 64 frames so ACKs and application
     * wakeups run between RX bursts. Remaining cached frames stay readable. */
    struct ether_tap *tap = PRIV(dev);
    if (pthread_mutex_trylock(&tap->lock) == 0) {
        if (tap->rx_batched)
            budget = 64;
        pthread_mutex_unlock(&tap->lock);
    }

    while (drained < budget) {
        int ret = ether_poll_helper(dev, ether_tap_read);
        if (ret < 0) {
            break;
        }
        drained++;
        if (ret > 0) {
            delivered++;
        }
    }
    more_work = (drained == budget && delivered > 0);
    /*
     * Any delivered frame keeps the fast cadence. A steady scp/ssh stream
     * delivers ~23 frames per 32KB TCP window -- well under the 256-frame
     * burst budget -- so gating the fast path on a FULL burst (the previous
     * more_work-only condition) classified every bulk-transfer round as idle
     * and let intr_step back off to the 50ms deep sleep between windows,
     * capping throughput near 32KB/50ms (~600KB/s). Idle rounds still return
     * -1 (delivered == 0), so the anti-spin backoff is preserved.
     */
    (void)more_work;
    return (delivered > 0) ? 0 : -1;
}

static struct net_device_ops ether_tap_ops = {
    .open = ether_tap_open,
    .close = ether_tap_close,
    .transmit = ether_tap_transmit,
    .flush = ether_tap_flush,
    .tryflush = ether_tap_tryflush,
};

struct net_device *
ether_tap_init(const char *name, const char *addr)
{
    struct net_device *dev;
    struct ether_tap *tap;

    dev = net_device_alloc(ether_setup_helper);
    if (!dev) {
        errorf("net_device_alloc() failure");
        return NULL;
    }
    if (addr) {
        if (ether_addr_pton(addr, dev->addr) == -1) {
            errorf("invalid address, addr=%s", addr);
            return NULL;
        }
    }
    dev->ops = &ether_tap_ops;
    tap = memory_alloc(sizeof(*tap));
    if (!tap) {
        slog("memory_alloc() failure");
        return NULL;
    }
    strncpy(tap->name, name, sizeof(tap->name)-1);
    tap->fd = -1;
    tap->irq = SIGIRQ;
    tap->batch = memory_alloc(ETHER_TAP_BATCH_BUF_SIZE);
    tap->batch_len = 0;
    tap->batch_frames = 0;
    tap->rx_batch = NULL;
    tap->rx_len = tap->rx_pos = 0;
    tap->rx_batched = 0;
    tap->link_gen = -1;
    tap->dev_pid = -1;
    tap->batch_since_ms = 0; /* TEMP-STALL-TRACE */
    tap->flush_tries = tap->flush_congested = tap->flush_hardfail = 0;
    dev->priv = tap;
    dev->next = NULL;
    if (net_device_register(dev) == -1) {
        errorf("net_device_register() failure");
        memory_free(tap);
        return NULL;
    }
    intr_request_irq(tap->irq, ether_tap_isr, NET_IRQ_SHARED, dev->name, dev);
    if (!link_dev) {
        struct timeval interval = {1, 0};
        link_dev = dev;
        if (net_timer_register("TAP link", interval, ether_tap_link_timer) == -1)
            errorf("net_timer_register() failure");
    }
    if (!arp_dev) {
        struct timeval interval = {ETHER_TAP_ARP_KEEPALIVE_S, 0};
        arp_dev = dev;
        if (net_timer_register("TAP arp", interval, ether_tap_arp_timer) == -1)
            errorf("net_timer_register() failure");
    }
    slog("ethernet device initialized, dev=%s", dev->name);
    return dev;
}

/* TEMP-STALL-TRACE: devcmd stat export of the TX-batch counters. A nonzero
 * held_ms with batch_len>0 means frames are sitting in the coalescer while
 * the device refuses them -- the "accepted by netd but never on the wire"
 * candidate. Counters only; no hot-path logging. */
int
ether_tap_stat_dump(char *buf, int size)
{
    struct net_device *dev = link_dev;
    struct ether_tap *tap;
    struct timeval now;
    uint32_t now_ms, held_ms = 0;
    size_t batch_len;
    int frames, n;
    uint32_t tries, congested, hardfail;

    if (!dev || size <= 0)
        return 0;
    tap = PRIV(dev);
    gettimeofday(&now, NULL);
    now_ms = (uint32_t)(now.tv_sec * 1000 + now.tv_usec / 1000);
    pthread_mutex_lock(&tap->lock);
    batch_len = tap->batch_len;
    frames = tap->batch_frames;
    if (batch_len > 0 && tap->batch_since_ms != 0)
        held_ms = now_ms - tap->batch_since_ms;
    tries = tap->flush_tries;
    congested = tap->flush_congested;
    hardfail = tap->flush_hardfail;
    pthread_mutex_unlock(&tap->lock);
    n = snprintf(buf, size,
        "tap %s batch_len=%zu frames=%d held_ms=%u flush_tries=%u congested=%u hardfail=%u\n",
        dev->name, batch_len, frames, held_ms, tries, congested, hardfail);
    return (n > size - 1) ? size - 1 : n;
}
