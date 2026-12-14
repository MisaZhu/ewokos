#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/time.h>
#include <pthread.h>

#include "../platform.h"

#include "util.h"
#include "net.h"
#include "ip.h"

#define DHCP_SERVER_PORT 67
#define DHCP_CLIENT_PORT 68

struct ip_hdr_fast {
    uint8_t vhl;
    uint8_t tos;
    uint16_t total;
    uint16_t id;
    uint16_t offset;
    uint8_t ttl;
    uint8_t protocol;
    uint16_t sum;
    uint32_t src;
    uint32_t dst;
};

struct tcp_hdr_fast {
    uint16_t src;
    uint16_t dst;
    uint32_t seq;
    uint32_t ack;
    uint8_t off;
    uint8_t flg;
    uint16_t wnd;
};

static int
net_packet_is_priority(uint16_t type, const uint8_t *data, size_t len)
{
    const struct ip_hdr_fast *iph;
    const struct tcp_hdr_fast *tcph;
    uint8_t ip_hlen;

    if (type != NET_PROTOCOL_TYPE_IP || len < sizeof(struct ip_hdr_fast)) {
        return 0;
    }

    iph = (const struct ip_hdr_fast *)data;
    ip_hlen = (iph->vhl & 0x0f) << 2;
    if ((iph->vhl >> 4) != IP_VERSION_IPV4 ||
        ip_hlen < IP_HDR_SIZE_MIN ||
        len < ip_hlen + sizeof(struct tcp_hdr_fast) ||
        iph->protocol != IP_PROTOCOL_TCP) {
        return 0;
    }

    tcph = (const struct tcp_hdr_fast *)(data + ip_hlen);
    if (tcph->flg & (0x02 | 0x04 | 0x01)) {
        return 1;
    }
    return 0;
}

static int
net_raw_protocol_interested(uint16_t type, const uint8_t *data, size_t len)
{
    size_t ihl;
    uint16_t total;
    uint16_t frag;
    uint16_t src_port;
    uint16_t dst_port;

    if (type != NET_PROTOCOL_TYPE_IP || !data || len < 20) {
        return 0;
    }
    if ((data[0] >> 4) != 4) {
        return 0;
    }

    ihl = (size_t)(data[0] & 0x0f) * 4;
    if (ihl < 20 || len < ihl + 8) {
        return 0;
    }
    total = (uint16_t)((data[2] << 8) | data[3]);
    if (total < ihl + 8 || len < total) {
        return 0;
    }
    frag = (uint16_t)((data[6] << 8) | data[7]);
    if ((frag & 0x3fff) != 0) {
        return 0;
    }
    if (data[9] != 17) {
        return 0;
    }

    src_port = (uint16_t)((data[ihl] << 8) | data[ihl + 1]);
    dst_port = (uint16_t)((data[ihl + 2] << 8) | data[ihl + 3]);
    return src_port == DHCP_SERVER_PORT && dst_port == DHCP_CLIENT_PORT;
}

static mutex_t protocol_queue_mutex = MUTEX_INITIALIZER;
#define NET_PROTOCOL_BATCH 64U

struct net_protocol {
    struct net_protocol *next;
    char name[16];
    uint16_t type;
    struct queue_head queue; /* input queue */
    void (*handler)(const uint8_t *data, size_t len, struct net_device *dev);
};

/* NOTE: the data follows immediately after the structure */
struct net_protocol_queue_entry {
    struct net_device *dev;
    size_t len;
};

struct net_timer {
    struct net_timer *next;
    char name[16];
    struct timeval interval;
    struct timeval last;
    void (*handler)(void);
};

struct net_event {
    struct net_event *next;
    int (*handler)(void *arg);
    void *arg;
};

static int
net_protocol_enqueue(struct net_protocol *proto, const uint8_t *data, size_t len, struct net_device *dev, uint16_t type)
{
    struct net_protocol_queue_entry *entry;
    int priority;

    /* every header field is assigned below and the payload is memcpy'd over,
       so calloc's zeroing of a full frame per packet is pure overhead */
    entry = malloc(sizeof(*entry) + len);
    if (!entry) {
        errorf("memory_alloc() failure");
        return -1;
    }
    entry->dev = dev;
    entry->len = len;
    memcpy(entry + 1, data, len);
    priority = net_packet_is_priority(type, data, len);
    mutex_lock(&protocol_queue_mutex);
    if (!(priority ? queue_push_front(&proto->queue, entry) :
                     queue_push(&proto->queue, entry))) {
        mutex_unlock(&protocol_queue_mutex);
        errorf("queue_push%s() failure", priority ? "_front" : "");
        memory_free(entry);
        return -1;
    }
    mutex_unlock(&protocol_queue_mutex);
    infof("queue pushed, dev=%s, type=%s(0x%04x), len=%zd\n", dev->name, proto->name, type, len);
    debugdump(data, len);
    raise_softirq(SIGNET);
    return 0;
}

/* NOTE: if you want to add/delete the entries after net_run(), you need to protect these lists with a mutex. */
static struct net_device *devices = NULL;
static struct net_protocol *protocols = NULL;
static struct net_timer *timers = NULL;
static struct net_event *events = NULL;

struct net_device *
net_device_alloc(void (*setup)(struct net_device *dev))
{
    struct net_device *dev;

    dev = memory_alloc(sizeof(*dev));
    if (!dev) {
        errorf("memory_alloc() failure");
        return NULL;
    }
    if (setup) {
        setup(dev);
    }
    return dev;
}

/* NOTE: must not be call after net_run() */
int
net_device_register(struct net_device *dev)
{
    static unsigned int index = 0;

    dev->index = index++;
    sprintf(dev->name, "net%d", dev->index);
    dev->next = devices;
    devices = dev;
    infof("registered, dev=%s, type=0x%04x", dev->name, dev->type);
    return 0;
}

static int
net_device_open(struct net_device *dev)
{
    if (NET_DEVICE_IS_UP(dev)) {
        errorf("already opened, dev=%s", dev->name);
        return -1;
    }
    if (dev->ops->open) {
        if (dev->ops->open(dev) == -1) {
            errorf("failure, dev=%s", dev->name);
            return -1;
        }
    }
    dev->flags |= NET_DEVICE_FLAG_UP;
    infof("dev=%s, state=%s", dev->name, NET_DEVICE_STATE(dev));
    return 0;
}

static int
net_device_close(struct net_device *dev)
{
    if (!NET_DEVICE_IS_UP(dev)) {
        errorf("not opened, dev=%s", dev->name);
        return -1;
    }
    if (dev->ops->close) {
        if (dev->ops->close(dev) == -1) {
            errorf("failure, dev=%s", dev->name);
            return -1;
        }
    }
    dev->flags &= ~NET_DEVICE_FLAG_UP;
    infof("dev=%s, state=%s", dev->name, NET_DEVICE_STATE(dev));
    return 0;
}

/* NOTE: must not be call after net_run() */
int
net_device_add_iface(struct net_device *dev, struct net_iface *iface)
{
    struct net_iface *entry;
    for (entry = dev->ifaces; entry; entry = entry->next) {
        if (entry->family == iface->family) {
            errorf("already exists, dev=%s, family=%d", dev->name, entry->family);
            return -1;
        }
    }
    iface->next = dev->ifaces;
    iface->dev = dev;
    dev->ifaces = iface;
    return 0;
}

struct net_iface *
net_device_get_iface(struct net_device *dev, int family)
{
    struct net_iface *entry;

    for (entry = dev->ifaces; entry; entry = entry->next) {
        if (entry->family == family) {
            break;
        }
    }
    return entry;
}

struct net_device *
net_device_get_loopback(void)
{
    struct net_device *dev;
    for (dev = devices; dev; dev = dev->next) {
        if (dev->flags & NET_DEVICE_FLAG_LOOPBACK) {
            return dev;
        }
    }
    return NULL;
}

int
net_device_output(struct net_device *dev, uint16_t type, const uint8_t *data, size_t len, const void *dst)
{
    if (!NET_DEVICE_IS_UP(dev)) {
        /*
         * Some devices (notably raspix /dev/wl0) can appear slightly after
         * netd starts its worker thread. Try to open on first real traffic so
         * late device readiness does not leave the interface permanently down.
         */
        if (net_device_open(dev) == -1) {
            errorf("not opened, dev=%s", dev->name);
            return -1;
        }
    }
    if (len > dev->mtu) {
        errorf("too long, dev=%s, mtu=%u, len=%zu", dev->name, dev->mtu, len);
        return -1;
    }
    debugf("dev=%s, type=%s(0x%04x), len=%zu", dev->name, net_protocol_name(type), type, len);
    debugdump(data, len);
    {
        int tr = dev->ops->transmit(dev, type, data, len, dst);
        if (tr == NET_DEVICE_TX_AGAIN) {
            /*
             * Transient: link not associated yet or WiFi TX credits momentarily
             * exhausted. The frame was not sent, but ARP/IP/TCP will retransmit,
             * so keep this off the error channel (avoids the benign early
             * "device transmit failure" storm during bring-up).
             */
            debugf("device busy (tx backpressure / link not ready), dev=%s, len=%zu",
                    dev->name, len);
            return -1;
        }
        if (tr == -1) {
            errorf("device transmit failure, dev=%s, len=%zu", dev->name, len);
            return -1;
        }
    }
    return 0;
}

/*
 * Push coalesced (batched) TX frames of every registered device to the wire.
 * Called at natural burst boundaries (end of a socket write) and from the
 * interrupt loop, so one-off frames (ARP/ICMP) do not sit in a batch waiting
 * for the next bulk writer.
 */
void
net_tx_flush(void)
{
    struct net_device *dev;
    for (dev = devices; dev; dev = dev->next) {
        if (NET_DEVICE_IS_UP(dev) && dev->ops && dev->ops->flush) {
            dev->ops->flush(dev);
        }
    }
}

/*
 * Non-blocking counterpart of net_tx_flush(). Used by the socket receive
 * path, which generates a window-update ACK that should reach the wire
 * immediately but must never park on device TX backpressure: doing so would
 * hold the device lock away from the interrupt loop's inbound drain and
 * stall RX for the whole backpressure window. Devices that do not batch TX
 * (or do not implement tryflush) are simply skipped -- intr_step() flushes
 * them at the end of every round anyway.
 */
void
net_tx_tryflush(void)
{
    struct net_device *dev;
    for (dev = devices; dev; dev = dev->next) {
        if (NET_DEVICE_IS_UP(dev) && dev->ops && dev->ops->tryflush) {
            dev->ops->tryflush(dev);
        }
    }
}

/*
 * Set by the protocol thread around its device drain. A frame pulled off the
 * wire there is already on the thread that would run net_protocol_handler(),
 * so queueing it costs a full-frame allocation, a full-frame copy and two
 * mutex round trips per packet for nothing.
 */
int net_direct_dispatch;

int
net_input_handler(uint16_t type, const uint8_t *data, size_t len, struct net_device *dev)
{
    struct net_protocol *proto;
    int raw_dhcp = net_raw_protocol_interested(type, data, len);

    for (proto = protocols; proto; proto = proto->next) {
        if (raw_dhcp) {
            if (proto->type == NET_PROTOCOL_TYPE_IP) {
                continue;
            }
            if (proto->type == NET_PROTOCOL_TYPE_RAW) {
                return net_protocol_enqueue(proto, data, len, dev, type);
            }
            continue;
        }
        if (proto->type == type) {
            if (net_direct_dispatch) {
                proto->handler(data, len, dev);
                return 0;
            }
            return net_protocol_enqueue(proto, data, len, dev, type);
        }
    }
    /* unsupported protocol */
    return 0;
}

/*
 * Queue-only variant of net_input_handler() for loopback transmit.
 *
 * loopback_transmit() runs on whichever thread sent the segment -- including
 * IPC workers inside tcp_send()/tcp_close() while they hold the stack mutex.
 * net_input_handler()'s inline path (net_direct_dispatch, a GLOBAL flag the
 * protocol thread raises around the tap drain) would then re-enter
 * tcp_receive() on that same thread; the response it emits re-locks the
 * non-recursive stack mutex and self-deadlocks the worker while still holding
 * the lock, wedging all of netd -- ICMP included, so ping/ssh/http die
 * together. Always enqueue so loopback frames are processed by the protocol
 * thread outside any sender's lock.
 */
int
net_input_enqueue(uint16_t type, const uint8_t *data, size_t len, struct net_device *dev)
{
    struct net_protocol *proto;

    for (proto = protocols; proto; proto = proto->next) {
        if (proto->type == type)
            return net_protocol_enqueue(proto, data, len, dev, type);
    }
    /* unsupported protocol */
    return 0;
}

/* NOTE: must not be call after net_run() */
int
net_protocol_register(const char *name, uint16_t type, void (*handler)(const uint8_t *data, size_t len, struct net_device *dev))
{
    struct net_protocol *proto;

    for (proto = protocols; proto; proto = proto->next) {
        if (type == proto->type) {
            errorf("already registered, type=%s(0x%04x), exist=%s(0x%04x)", name, type, proto->name, proto->type);
            return -1;
        }
    }
    proto = memory_alloc(sizeof(*proto));
    if (!proto) {
        errorf("memory_alloc() failure");
        return -1;
    }
    strncpy(proto->name, name, sizeof(proto->name)-1);
    proto->type = type;
    proto->handler = handler;
    proto->next = protocols;
    protocols = proto;
    infof("registered, type=%s(0x%04x) handle=%08x", proto->name, type);
    return 0;
}

char *
net_protocol_name(uint16_t type)
{
    struct net_protocol *entry;

    for (entry = protocols; entry; entry = entry->next) {
        if (entry->type == type) {
            return entry->name;
        }
    }
    return "UNKNOWN";
}

int
net_protocol_handler(void)
{
    struct net_protocol *proto;
    struct net_protocol_queue_entry *entry;
    unsigned int handled = 0;
    int more_pending = 0;

    /*
     * Drain protocol work in bounded batches. Under telnetd/sshd load the tap
     * ISR can keep enqueueing frames fast enough that a full-queue drain never
     * yields, pinning the protocol thread in RUN and starving netd's IPC
     * dispatch responsiveness. Process a limited batch, then re-arm SIGNET if
     * any queue still has work so the next loop can continue fairly.
     */
    for (proto = protocols; proto; proto = proto->next) {
        while (handled < NET_PROTOCOL_BATCH) {
            mutex_lock(&protocol_queue_mutex);
            entry = queue_pop(&proto->queue);
            if (entry == NULL) {
                mutex_unlock(&protocol_queue_mutex);
                break;
            }
            more_pending |= (proto->queue.num != 0);
            mutex_unlock(&protocol_queue_mutex);

            debugf("queue popped, dev=%s, type=0x%04x, len=%zd", entry->dev->name, proto->type, entry->len);
            //debugdump((uint8_t *)(entry+1), entry->len);
            proto->handler((uint8_t *)(entry+1), entry->len, entry->dev);
            free(entry);
            handled++;
        }
        if (handled >= NET_PROTOCOL_BATCH) {
            break;
        }
    }

    if (!more_pending) {
        mutex_lock(&protocol_queue_mutex);
        for (proto = protocols; proto; proto = proto->next) {
            if (proto->queue.num != 0) {
                more_pending = 1;
                break;
            }
        }
        mutex_unlock(&protocol_queue_mutex);
    }

    if (more_pending) {
        raise_softirq(SIGNET);
    }
    return (int)handled;
}

/* NOTE: must not be call after net_run() */
int
net_timer_register(const char *name, struct timeval interval, void (*handler)(void))
{
    struct net_timer *timer;

    timer = memory_alloc(sizeof(*timer));
    if (!timer) {
        errorf("memory_alloc() failure");
        return -1;
    }
    strncpy(timer->name, name, sizeof(timer->name)-1);
    timer->interval = interval;
    gettimeofday(&timer->last, NULL);
    timer->handler = handler;
    timer->next = timers;
    timers = timer;
    infof("registered: %s interval={%ld, %ld}", timer->name, interval.tv_sec, interval.tv_usec);
    return 0;
}

int
net_timer_handler(void)
{
    struct net_timer *timer;
    struct timeval now, diff;

    for (timer = timers; timer; timer = timer->next) {
        gettimeofday(&now, NULL);
        timersub(&now, &timer->last, &diff);
        if (timercmp(&timer->interval, &diff, <) != 0) { /* true (!0) or false (0) */
            timer->handler();
            timer->last = now;
        }
    }
    return 0;
}

int
net_interrupt(void)
{
    infof("interrupt\n");
    raise_softirq(SIGINT);	
    /* getpid(2) and kill(2) are signal safety functions. see signal-safety(7). */
    return 0;
}

/* NOTE: must not be call after net_run() */
int
net_event_subscribe(int (*handler)(void *arg), void *arg)
{
    struct net_event *event;

    event = memory_alloc(sizeof(*event));
    if (!event) {
        errorf("memory_alloc() failure");
        return -1;
    }
    event->handler = handler;
    event->arg = arg;
    event->next = events;
    events = event;
    return 0;
}

int
net_event_handler(void)
{
    struct net_event *event;
    int handled = 0;

    for (event = events; event; event = event->next) {
        handled += event->handler(event->arg);
    }
    return handled;
}

/*
 * Bring every registered device online. The protocol engine itself runs as
 * intr_step() rounds on the caller's thread (netd drives it from
 * device_run()'s loop_step), so no thread is spawned here.
 */
int
net_run(void)
{
    struct net_device *dev;

    debugf("open all devices...");
    for (dev = devices; dev; dev = dev->next) {
        net_device_open(dev);
    }
    return 0;
}

void
net_shutdown(void)
{
    struct net_device *dev;

    debugf("close all devices...");
    for (dev = devices; dev; dev = dev->next) {
        net_device_close(dev);
    }
    debugf("shutdown");
}

#include "arp.h"
#include "ip.h"
#include "icmp.h"
#include "udp.h"
#include "tcp.h"

int
net_init(void)
{
    if (intr_init() == -1) {
        errorf("intr_init() failure");
        return -1;
    }
    if (dhcp_init() == -1) {
        errorf("raw_init() failure");
        return -1;
    }
    if (arp_init() == -1) {
        errorf("arp_init() failure");
        return -1;
    }
    if (ip_init() == -1) {
        errorf("ip_init() failure");
        return -1;
    }
    if (icmp_init() == -1) {
        errorf("icmp_init() failure");
        return -1;
    }
    if (udp_init() == -1) {
        errorf("udp_init() failure");
        return -1;
    }
    if (tcp_init() == -1) {
        errorf("tcp_init() failure");
        return -1;
    }
    infof("initialized");
    return 0;
}
