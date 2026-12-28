#include <stdlib.h>
#include <string.h>
#include <poll.h>
#include <ewoksys/vfs.h>
#include <ewoksys/semaphore.h>

#include "stack/util.h"
#include "stack/net.h"
#include "stack/tcp.h"
#include "platform.h"
#include "task.h"

struct irq_entry {
    struct irq_entry *next;
    unsigned int irq;
    int (*handler)(unsigned int irq, void *dev);
    int flags;
    char name[16];
    void *dev;
};

struct irq_entry *irq_vec;

int
intr_request_irq(unsigned int irq, int (*handler)(unsigned int irq, void *dev), int flags, const char *name, void *dev)
{
    debugf("irq=%u, handler=%p, flags=%d, name=%s, dev=%p", irq, handler, flags, name, dev);
    struct irq_entry *entry;
    for (entry = irq_vec; entry; entry = entry->next) {
        if (entry->irq == irq) {
            if (entry->flags ^ NET_IRQ_SHARED || flags ^ NET_IRQ_SHARED) {
                errorf("conflicts with already registered IRQs");
                return -1;
            }
        }
    }
    entry = memory_alloc(sizeof(*entry));
    if (!entry) {
        errorf("memory_alloc() failure");
        return -1;
    }
    entry->irq = irq;
    entry->handler = handler;
    entry->flags = flags;
    strncpy(entry->name, name, sizeof(entry->name)-1);
    entry->dev = dev;
    entry->next = irq_vec;
    irq_vec = entry;
    debugf("registered: irq=%u, name=%s", irq, name);
    return 0;
}

struct irq_entry *irq_vec;
#define NET_BLOCK_EVT 66666
static uint32_t gSignel[SIGMAX] = {0};
static mutex_t gSignelLock = MUTEX_INITIALIZER;

/*
 * usleep() is quantised to kernel timer ticks: sleep_counter is only
 * decremented from the timer IRQ (irq_do_timer0 -> renew_kernel_tic ->
 * renew_sleep_counter), so a request of N us actually costs
 * ceil(N / tick_period) ticks. With the shipped timer_freq of 1024Hz
 * (tick = 976us) the historical 1000us busy cadence left 24us on the
 * counter after the first tick and therefore ALWAYS slept two ticks
 * (~1.95ms worst case, ~1.46ms average). That halved the protocol-engine
 * round rate and added ~1.5-2ms to every ACK, every reader wakeup and
 * every send-window reopen -- a pure software tax that capped throughput
 * at window/round-trip no matter how fast the link was.
 *
 * 400us is below the tick period at any timer_freq the kernel accepts
 * (>= 256Hz), so the busy cadence now always wakes on the first tick after
 * the request: 0..976us, ~490us average -- roughly 3x tighter than before.
 */
#define NETD_BUSY_SLEEP_US 400U
#define NETD_IDLE_SLEEP_STEP_US 1000U
#define NETD_IDLE_SLEEP_MAX_US 10000U
#define NETD_DEEP_IDLE_SLEEP_MAX_US 50000U

/*
 * powerd sleep fan-out: while the board is asleep the idle cadence cap rises
 * to 500ms so this core can stay in PSCI power-down between rounds (the
 * kernel re-park sweep is 200ms; a <=50ms idle poll keeps pulling the core
 * back into powered WFI). Real traffic still takes the busy fast path, and
 * the tap-fd poll wakes immediately on wland's RX edge, so an asleep board
 * still answers incoming packets without waiting out the long timeout.
 */
#define NETD_SLEEP_IDLE_SLEEP_MAX_US 500000U
static volatile int intr_sleeping;

void intr_set_sleep(int on) {
    intr_sleeping = on ? 1 : 0;
}

/*
 * Bound on the tap->protocol re-poll passes inside one round. Frames keep
 * landing while a pass runs (the tap drain is a synchronous IPC to the
 * driver and pool workers feed the stack concurrently), so the round loops
 * until nothing moved -- but a permanently-ready device must not be able to
 * starve the adaptive sleep at the end of the round.
 */
#define NETD_ROUND_PASSES_MAX 4

/*
 * Consecutive end-of-round poll() wakeups that serviced no work before netd
 * stops trusting the tap fd's readiness and paces the loop with a real usleep.
 * intr_step()'s poll is netd's only throttle -- device_run() re-enters
 * loop_step in a tight while(!terminated) loop with no sleep of its own -- so
 * a persistently-ready fd (a stuck/errored tap, or a readiness the RX path
 * cannot drain) would otherwise hard-spin netd at 100% CPU. A healthy link
 * drains frames every round and never reaches this threshold.
 */
#define NETD_STUCK_READY_ROUNDS_MAX 8

static uint32_t softirq_pending(uint32_t sig)
{
    uint32_t pending = 0;

    if (sig >= SIGMAX)
        return 0;

    mutex_lock(&gSignelLock);
    pending = gSignel[sig];
    mutex_unlock(&gSignelLock);
    return pending;
}

static int softirq_take(uint32_t sig)
{
    int pending = 0;

    if (sig >= SIGMAX)
        return 0;

    mutex_lock(&gSignelLock);
    if (gSignel[sig] != 0) {
        gSignel[sig] = 0;
        pending = 1;
    }
    mutex_unlock(&gSignelLock);
    return pending;
}

void raise_softirq(uint32_t  sig){
    if(sig < SIGMAX){
        mutex_lock(&gSignelLock);
        gSignel[sig] = 1;
        mutex_unlock(&gSignelLock);
    }
}

/*
 * Single tap fd registered by ether_tap_init/reopen. intr_step() polls on
 * this fd instead of a plain usleep so that wland's VFS_EVT_RD wakeup
 * (issued on 0->1 rx_queue depth transition) immediately breaks the sleep.
 * EwokOS single-fd poll uses proc_block_timeout(node, ...) -- a node-scoped
 * kernel block that vfs_wakeup can interrupt without busy-looping.
 */
static int g_tap_poll_fd = -1;

void intr_set_poll_fd(int fd) {
    g_tap_poll_fd = fd;
}

int intr_poll_once(void) {
    struct irq_entry *entry;
    int handled = 0;

    while (softirq_take(SIGNET)) {
        net_protocol_handler();
        handled = 1;
    }
    while (softirq_take(SIGINT)) {
        if (net_event_handler() > 0) {
            handled = 1;
        }
    }
    for (entry = irq_vec; entry; entry = entry->next) {
        if (entry->irq == SIGIRQ && entry->handler(entry->irq, entry->dev) == 0) {
            handled = 1;
        }
    }
    if (softirq_pending(SIGNET)) {
        while (softirq_take(SIGNET)) {
            net_protocol_handler();
            handled = 1;
        }
    }
    return handled;
}

/*
 * One protocol-engine round: poll the tap, drain what it enqueued, run
 * timers, flush deferred VFS wakeups, then sleep by the adaptive cadence
 * below. Driven by the main thread via device_run()'s loop_step (under
 * IPC_MULTI_TASK the kernel worker pool serves IPC and never touches the
 * main context), so netd needs no dedicated protocol thread.
 */
void intr_step(void) {
    struct irq_entry *entry;
    static uint32_t sleep_us = NETD_BUSY_SLEEP_US;
    static uint32_t tap_rounds = 0;
    static uint32_t stuck_ready_rounds = 0;
    int protocol_more_pending = 0;
    int event_ready = 0;
    int tap_pending = 0;
    int tap_drained = 0;
    int tcp_timer_due = -1;
    int passes = 0;
    int progress;
    int did_work = 0;

    do {
        progress = 0;

        /*
         * Poll the device BEFORE draining the protocol queue.
         *
         * ether_tap_isr() -> ether_poll_helper() -> net_input_handler() ->
         * net_protocol_enqueue() raises SIGNET, so a frame pulled off the
         * wire in this pass reaches ip_input()/tcp_input() in the very same
         * pass. The previous order (drain SIGNET first, then run the tap
         * ISR, with no re-drain afterwards) parked every inbound frame in
         * the protocol queue for one whole extra round: an incoming ACK
         * reopened the send window a round late and incoming data woke the
         * parked reader a round late. At the old two-tick cadence that was
         * ~2ms of pure software latency on every single packet, which is
         * what pinned both machine.virt (virtio-net, effectively unlimited
         * link) and raspix (WLAN) to the same low plateau.
         */
        for (entry = irq_vec; entry; entry = entry->next) {
            if (entry->irq == SIGIRQ) {
                /* We are on the protocol thread: let the drain hand frames
                 * straight to their handler instead of queueing a copy. */
                net_direct_dispatch = 1;
                int r = entry->handler(entry->irq, entry->dev);
                net_direct_dispatch = 0;
                if (r == 0) {
                    tap_pending = 1;
                    progress = 1;
                } else if (r > 0) {
                    tap_drained = 1;
                    progress = 1;
                }
            }
        }

        /*
         * net_protocol_handler() re-raises SIGNET while frames remain, so
         * this loop empties the queue completely in one pass.
         */
        while (softirq_take(SIGNET)) {
            net_protocol_handler();
            progress = 1;
        }
        /*
         * Preserve the old dedicated protocol-thread cadence: only force the
         * fast path when packets continue arriving while we are draining the
         * current batch. A single queued frame should still allow the unified
         * loop to back off once the queue becomes empty.
         */
        if (softirq_pending(SIGNET))
            protocol_more_pending = 1;

        while (softirq_take(SIGINT)) {
            if (net_event_handler() > 0) {
                event_ready = 1;
                progress = 1;
            }
        }
    } while (progress && ++passes < NETD_ROUND_PASSES_MAX);

    {
        net_timer_handler();

        /*
         * Push any coalesced tap frames left by one-off senders (ARP replies,
         * ICMP, short UDP) so they do not wait for the next bulk writer.
         *
         * tryflush, not flush: this is the main thread, and the RX drain above
         * runs BEFORE this in the same round. The blocking flush parks up to
         * ETHER_TAP_TX_WAIT_MS * ETHER_TAP_TX_WR_RETRY_MAX (~800ms) on wl0 TX
         * backpressure, delaying the NEXT round's inbound drain by that whole
         * window -- ACKs pile in the wl0 RX queue, overflow and collapse the
         * send window (the "sshd output stalls halfway until the client types"
         * bug). A congested batch is retained and retried every round (<= one
         * cadence period), the correct back-off; tcp_inflight_pending() pins
         * that cadence to the busy 400us while segments are still unacked, so
         * TX resumes within one busy round of the device becoming writable.
         */
        net_tx_tryflush();
        /*
         * The flush above may have drained batch room: re-emit, in order,
         * any TCP segments the device refused earlier and wake their
         * writers. Doing it here (not only from the 10ms TCP timer) bounds
         * an upload stall to one protocol round. Push what it queued.
         */
        tcp_tx_resume();
        net_tx_tryflush();

        kernel_tic(NULL, NULL);

        tcp_timer_due = tcp_timer_due_us();

        uint32_t idle_max = intr_sleeping ?
            NETD_SLEEP_IDLE_SLEEP_MAX_US : NETD_DEEP_IDLE_SLEEP_MAX_US;

        if (protocol_more_pending || event_ready) {
            sleep_us = NETD_BUSY_SLEEP_US;
        } else if (tap_pending) {
            /*
             * Keep the fast cadence for every tap-delivered round. On raspix
             * bulk upload, wl0-drain is predominantly carrying inbound TCP ACKs:
             * any backoff here lets ACK bursts accumulate in the wland RX queue,
             * which then overflows and collapses the sender's effective window
             * back to the ~500KB/s plateau. The older 4ms path was much worse;
             * a 2ms fallback is still too slow for this ACK-return workload.
             * Stay at the busy cadence whenever tap work was observed and rely
             * on the no-packet branches below for idle CPU reduction instead of
             * penalizing ACK service.
             */
            sleep_us = NETD_BUSY_SLEEP_US;
            tap_rounds++;
        } else if (tcp_inflight_pending()) {
            /*
             * Freshly-sent unacked segments: the peer's ACKs are due within
             * ~1 RTT, far sooner than any timer deadline below. Without this,
             * one empty tap round mid-transfer jumped straight into the
             * tcp_timer_due branch (RTO is 100s of ms away -> clamped 50ms
             * deep sleep) and every 32KB send window stalled ~50ms waiting
             * for its ACKs to be polled, capping scp at ~500-600KB/s. The
             * 50ms freshness bound inside tcp_inflight_pending() prevents a
             * dead-peer retransmit storm from pinning this fast path.
             */
            sleep_us = NETD_BUSY_SLEEP_US;
        } else if (tcp_timer_due >= 0) {
            if (tcp_timer_due == 0) {
                sleep_us = NETD_BUSY_SLEEP_US;
            } else {
                /*
                 * Sleep until the nearest TCP timer deadline instead of
                 * spinning at a synthetic fixed cadence whenever any timer
                 * exists (TIME_WAIT, delayed ACK, persist, retransmit).
                 */
                sleep_us = (uint32_t)tcp_timer_due;
                if (sleep_us < NETD_BUSY_SLEEP_US)
                    sleep_us = NETD_BUSY_SLEEP_US;
                if (sleep_us > idle_max)
                    sleep_us = idle_max;
            }
        } else {
            tap_rounds = 0;
            /*
             * TCP timers are evaluated against wall-clock time in
             * net_timer_handler(), so keeping the loop pinned at the busy
             * cadence whenever a retransmit/TIME_WAIT entry exists just burns
             * CPU. Only real packets or read-ready wakeups need the fast path.
             */
            if (intr_sleeping) {
                /* Asleep with no work: jump straight to the long cadence;
                 * the gradual awake ramp would take minutes to get there. */
                sleep_us = idle_max;
            } else if (sleep_us > idle_max) {
                /* Just woken: drop back from the sleep cadence at once. */
                sleep_us = idle_max;
            } else if (sleep_us < idle_max) {
                sleep_us += NETD_IDLE_SLEEP_STEP_US;
                if (sleep_us > idle_max) {
                    sleep_us = idle_max;
                }
            }
        }
        /*
         * Deliver the VFS wakeups queued by this round's packet/timer
         * processing (and by pool-worker teardown) with no netd lock held.
         * Flushing here, after the stack work and before the sleep, gives
         * zero added latency for stack-generated RD/WR edges and replaces
         * the old dedicated flusher thread.
         */
        task_flush_wakeups();
        /*
         * Sleep on the tap fd with POLLIN so wland's VFS_EVT_RD wakeup
         * (brcm_wakeup_dev on rx_queue 0->1) breaks the sleep immediately
         * instead of waiting for the full adaptive timeout. Single-fd poll
         * uses proc_block_timeout(node, ...) in EwokOS -- efficient kernel
         * park, no busy-loop. Falls back to usleep if no fd registered yet.
         *
         * This poll is netd's ONLY pacing: device_run() re-enters loop_step in
         * a tight while(!terminated) loop with no sleep of its own (vdevice.c),
         * so poll() cannot be treated as an unconditional sleep -- its return
         * value must be honoured. When the tap fd stays continuously ready for
         * a round that drained nothing (a stuck/errored fd, or a readiness the
         * RX path cannot consume -- e.g. while a concurrent sender parks on
         * tap->lock inside the bounded TX POLLOUT wait), poll returns at once,
         * the round makes no progress, and re-entering intr_step with zero
         * delay hard-spins netd at 100% CPU. That is the WiFi-association-
         * failure burn. Count consecutive ready-but-idle rounds and, past a
         * small threshold, pace with a real usleep; a genuinely busy link
         * delivers frames every round (did_work), resets the counter, and keeps
         * the zero-added-latency poll wakeup, so healthy RX is unaffected.
         */
        did_work = (tap_pending || tap_drained || protocol_more_pending || event_ready);
        if (g_tap_poll_fd >= 0) {
            /*
             * Microsecond-resolution wait. poll() takes milliseconds, so the
             * 400us busy cadence was rounded up to 1000us and, because the
             * kernel decrements a timed block once per 976us tick, cost TWO
             * ticks per round -- the same two-tick tax the usleep() comment
             * above describes, re-introduced through poll(). That doubled
             * the per-packet software RTT during bulk transfers (measured
             * srtt 12-13ms on a 5.6ms-ping link). vfs_block_by_fd_timeout()
             * parks on the tap node like poll() did (wland's VFS_EVT_RD edge
             * still breaks the wait at once) but honours the usec request,
             * so a 400us cadence wakes on the first tick.
             */
            int pr = vfs_block_by_fd_timeout(g_tap_poll_fd, VFS_EVT_RD, sleep_us) == 0;
            if (pr && !did_work) {
                /* Ready, yet nothing was serviced this round: bound the rate
                 * so a persistently-ready fd cannot spin the loop. Once the
                 * threshold is reached every such round parks for sleep_us
                 * (already backed off toward the deep-idle cap), so CPU drops
                 * to the paced cadence; a real frame drained next round sets
                 * did_work and clears the counter, restoring the fast path. */
                if (stuck_ready_rounds < NETD_STUCK_READY_ROUNDS_MAX)
                    stuck_ready_rounds++;
                if (stuck_ready_rounds >= NETD_STUCK_READY_ROUNDS_MAX)
                    usleep(sleep_us);
            } else {
                stuck_ready_rounds = 0;
            }
        } else {
            usleep(sleep_us);
        }
    }
    return;
}

int
intr_init(void)
{
    return 0;
}
