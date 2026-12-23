#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/errno.h>
#include <sys/time.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/klog.h>

#include "../platform.h"

#include "util.h"
#include "net.h"
#include "ip.h"
#include "udp.h"
#include "../task.h"
#include "sock.h"

#define UDP_PCB_SIZE 64

#define UDP_PCB_STATE_FREE    0
#define UDP_PCB_STATE_OPEN    1
#define UDP_PCB_STATE_CLOSING 2

/* see https://tools.ietf.org/html/rfc6335 */
#define UDP_SOURCE_PORT_MIN 49152
#define UDP_SOURCE_PORT_MAX 65535

struct pseudo_hdr {
    uint32_t src;
    uint32_t dst;
    uint8_t zero;
    uint8_t protocol;
    uint16_t len;
};

struct udp_hdr {
    uint16_t src;
    uint16_t dst;
    uint16_t len;
    uint16_t sum;
};

struct udp_pcb {
    int state;
    struct ip_endpoint local;
    struct queue_head queue; /* receive queue */
    struct sched_ctx ctx;
};

/* NOTE: the data follows immediately after the structure */
struct udp_queue_entry {
    struct ip_endpoint foreign;
    uint16_t len;
};

static mutex_t mutex = MUTEX_INITIALIZER;
static struct udp_pcb pcbs[UDP_PCB_SIZE];

static int
udp_pcb_used_count(void)
{
    int used = 0;
    struct udp_pcb *pcb;

    for (pcb = pcbs; pcb < tailof(pcbs); pcb++) {
        if (pcb->state != UDP_PCB_STATE_FREE) {
            used++;
        }
    }
    return used;
}

static void
udp_dump(const uint8_t *data, size_t len)
{
#ifdef NET_DEBUG
    struct udp_hdr *hdr;

    hdr = (struct udp_hdr *)data;
    slog( "        src: %u\n", ntoh16(hdr->src));
    slog( "        dst: %u\n", ntoh16(hdr->dst));
    slog( "        len: %u\n", ntoh16(hdr->len));
    slog( "        sum: 0x%04x\n", ntoh16(hdr->sum));
#ifdef HEXDUMP
    hexdump(stderr, data, len);
#endif
#endif
}

/*
 * UDP Protocol Control Block (PCB)
 *
 * NOTE: UDP PCB functions must be called after mutex locked
 */

static struct udp_pcb *
udp_pcb_alloc(void)
{
    struct udp_pcb *pcb;

    for (pcb = pcbs; pcb < tailof(pcbs); pcb++) {
        if (pcb->state == UDP_PCB_STATE_FREE) {
            pcb->state = UDP_PCB_STATE_OPEN;
            sched_ctx_init(&pcb->ctx);
            return pcb;
        }
    }
    return NULL;
}

static void
udp_pcb_release(struct udp_pcb *pcb)
{
    struct queue_entry *entry;

    pcb->state = UDP_PCB_STATE_CLOSING;

    // First, clean up all queued data regardless of sched_ctx_destroy result
    while ((entry = queue_pop(&pcb->queue)) != NULL) {
        memory_free(entry);
    }
    // Reset queue to empty state
    pcb->queue.num = 0;
    pcb->queue.head = NULL;
    pcb->queue.tail = NULL;

    // CRITICAL: Wake up any process waiting on this pcb before releasing it.
    // This prevents the race condition where sched_sleep is blocked on this ctx
    // and the pcb is released, causing sched_sleep to access freed memory.
    // sched_ctx_destroy will wait for all waiters to exit before returning.
    sched_ctx_destroy(&pcb->ctx);

    pcb->state = UDP_PCB_STATE_FREE;
    pcb->local.addr = IP_ADDR_ANY;
    pcb->local.port = 0;
}

static struct udp_pcb *
udp_pcb_select(ip_addr_t addr, uint16_t port)
{
    struct udp_pcb *pcb;

    for (pcb = pcbs; pcb < tailof(pcbs); pcb++) {
        if (pcb->state == UDP_PCB_STATE_OPEN) {
            if ((pcb->local.addr == IP_ADDR_ANY || pcb->local.addr == addr) && pcb->local.port == port) {
                return pcb;
            }
        }
    }
    return NULL;
}

static struct udp_pcb *
udp_pcb_get(int id)
{
    struct udp_pcb *pcb;

    if (id < 0 || id >= (int)countof(pcbs)) {
        /* out of range */
        return NULL;
    }
    pcb = &pcbs[id];
    if (pcb->state != UDP_PCB_STATE_OPEN) {
        return NULL;
    }
    return pcb;
}

static int
udp_pcb_id(struct udp_pcb *pcb)
{
    return indexof(pcbs, pcb);
}

static void
udp_input(const uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst, struct ip_iface *iface)
{
    struct pseudo_hdr pseudo;
    uint16_t psum = 0;
    struct udp_hdr *hdr;
    char addr1[IP_ADDR_STR_LEN];
    char addr2[IP_ADDR_STR_LEN];
    struct udp_pcb *pcb;
    struct udp_queue_entry *entry;
    if (len < sizeof(*hdr)) {
        errorf("too short");
        return;
    }
    hdr = (struct udp_hdr *)data;
    if (len != ntoh16(hdr->len)) { /* just to make sure */
        errorf("length error: len=%zu, hdr->len=%u", len, ntoh16(hdr->len));
        return;
    }
    pseudo.src = src;
    pseudo.dst = dst;
    pseudo.zero = 0;
    pseudo.protocol = IP_PROTOCOL_UDP;
    pseudo.len = hton16(len);
    if (hdr->sum != 0) {
        psum = ~cksum16((uint16_t *)&pseudo, sizeof(pseudo), 0);
        if (cksum16((uint16_t *)hdr, len, psum) != 0) {
            errorf("checksum error: sum=0x%04x, verify=0x%04x", ntoh16(hdr->sum), ntoh16(cksum16((uint16_t *)hdr, len, -hdr->sum + psum)));
            return;
        }
    }
    debugf("%s:%d => %s:%d, len=%zu (payload=%zu)",
        ip_addr_ntop(src, addr1, sizeof(addr1)), ntoh16(hdr->src),
        ip_addr_ntop(dst, addr2, sizeof(addr2)), ntoh16(hdr->dst),
        len, len - sizeof(*hdr));
    udp_dump(data, len);
    mutex_lock(&mutex);
    pcb = udp_pcb_select(dst, hdr->dst);
    if (!pcb) {
        /* port is not in use */
        mutex_unlock(&mutex);
        return;
    }
    /* every header field is assigned below and the payload is memcpy'd over,
       so calloc's zeroing of ~1.5KB per datagram is pure overhead */
    entry = malloc(sizeof(*entry) + (len - sizeof(*hdr)));
    if (!entry) {
        mutex_unlock(&mutex);
        errorf("memory_alloc() failure");
        return;
    }
    entry->foreign.addr = src;
    entry->foreign.port = hdr->src;
    entry->len = len - sizeof(*hdr);
    memcpy(entry + 1, hdr + 1, entry->len);
    /*
     * Only the empty->non-empty edge needs a reader wakeup: a reader drains
     * the queue until it is empty, so waking it again for every further frame
     * of the same burst just repeats the task-list walk and the VFS wakeup
     * queueing once per packet.
     */
    int was_empty = (queue_peek(&pcb->queue) == NULL);
    if (!queue_push(&pcb->queue, entry)) {
        mutex_unlock(&mutex);
        errorf("queue_push() failure");
        return;
    }
    // Wake up the process waiting for data (only if there are waiters)
    if (pcb->ctx.wc > 0) {
        sched_wakeup(&pcb->ctx);
    }
    if (was_empty)
        task_wakeup_udp_readers(udp_pcb_id(pcb));
    mutex_unlock(&mutex);
}
ssize_t
udp_output(struct ip_endpoint *src, struct ip_endpoint *dst, const  uint8_t *data, size_t len)
{
    struct udp_hdr *hdr;
    struct pseudo_hdr pseudo;
    uint16_t total, psum = 0;
    char ep1[IP_ENDPOINT_STR_LEN];
    char ep2[IP_ENDPOINT_STR_LEN];
    uint8_t sbuf[2048 + IP_HDR_SIZE_MIN];
    uint8_t *buf;

    if (len > IP_PAYLOAD_SIZE_MAX - sizeof(*hdr)) {
        errorf("too long");
        return -1;
    }
    total = sizeof(*hdr) + len;
    /* Fast path: MTU-sized datagrams avoid the per-packet heap alloc/free.
       The datagram is built behind IP-header headroom so ip_output_prepend()
       can put the header in place instead of copying the payload again. */
    if (total + IP_HDR_SIZE_MIN <= sizeof(sbuf)) {
        buf = sbuf + IP_HDR_SIZE_MIN;
    } else {
        uint8_t *raw = malloc(total + IP_HDR_SIZE_MIN);
        if(!raw)
            return -1;
        buf = raw + IP_HDR_SIZE_MIN;
    }

    hdr = (struct udp_hdr *)buf;
    hdr->src = src->port;
    hdr->dst = dst->port;
    hdr->len = hton16(total);
    hdr->sum = 0;
    memcpy(hdr + 1, data, len);
    pseudo.src = src->addr;
    pseudo.dst = dst->addr;
    pseudo.zero = 0;
    pseudo.protocol = IP_PROTOCOL_UDP;
    pseudo.len = hton16(total);
    psum = ~cksum16((uint16_t *)&pseudo, sizeof(pseudo), 0);
    hdr->sum = cksum16((uint16_t *)hdr, total, psum);
    udp_dump((uint8_t *)hdr, total);
    int ret = ip_output_prepend(IP_PROTOCOL_UDP, buf, total, src->addr, dst->addr);
    TRACE();
    if (buf != sbuf + IP_HDR_SIZE_MIN)
        free(buf - IP_HDR_SIZE_MIN);
    if(ret < 0){
        errorf("ip_output() failure");
    }
    return len;
}

static int
event_handler(void *arg)
{
    struct udp_pcb *pcb;
    int handled = 0;

    (void)arg;

    mutex_lock(&mutex);
    for (pcb = pcbs; pcb < tailof(pcbs); pcb++) {
        if (pcb->state == UDP_PCB_STATE_OPEN && pcb->ctx.sleeping) {
            sched_interrupt(&pcb->ctx);
            handled++;
        }
    }
    mutex_unlock(&mutex);
    return handled;
}

int
udp_init(void)
{
    if (ip_protocol_register("UDP", IP_PROTOCOL_UDP, udp_input) == -1) {
        errorf("ip_protocol_register() failure");
        return -1;
    }
    net_event_subscribe(event_handler, NULL);
    return 0;
}

/*
 * UDP User Commands
 */

int
udp_open(void)
{
    struct udp_pcb *pcb;
    int id;

    mutex_lock(&mutex);
    infof("udp_open begin: used=%d max=%d", udp_pcb_used_count(), UDP_PCB_SIZE);
    pcb = udp_pcb_alloc();
    if (!pcb) {
        errorf("udp_pcb_alloc() failure: used=%d max=%d", udp_pcb_used_count(), UDP_PCB_SIZE);
        mutex_unlock(&mutex);
        return -1;
    }
    id = udp_pcb_id(pcb);
    infof("udp_open ok: id=%d used=%d max=%d", id, udp_pcb_used_count(), UDP_PCB_SIZE);
    mutex_unlock(&mutex);
    return id;
}

int
udp_close(int id)
{
    struct udp_pcb *pcb;

    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        errorf("pcb not found, id=%d", id);
        mutex_unlock(&mutex);
        return -1;
    }
    udp_pcb_release(pcb);
    mutex_unlock(&mutex);
    return 0;
}

int
udp_bind(int id, struct ip_endpoint *local)
{
    struct udp_pcb *pcb, *exist;
    char ep1[IP_ENDPOINT_STR_LEN];
    char ep2[IP_ENDPOINT_STR_LEN];

    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        errorf("pcb not found, id=%d", id);
        mutex_unlock(&mutex);
        return -1;
    }
    if (local->port == 0) {
        int p;
        int found = 0;
        for (p = UDP_SOURCE_PORT_MIN; p <= UDP_SOURCE_PORT_MAX; p++) {
            if (!udp_pcb_select(local->addr, hton16(p))) {
                local->port = hton16(p);
                found = 1;
                break;
            }
        }
        if (!found) {
            mutex_unlock(&mutex);
            errno = EADDRINUSE;
            return -1;
        }
    }
    exist = udp_pcb_select(local->addr, local->port);
    if (exist && exist != pcb) {
        errorf("already in use, id=%d, want=%s, exist=%s",
            id, ip_endpoint_ntop(local, ep1, sizeof(ep1)), ip_endpoint_ntop(&exist->local, ep2, sizeof(ep2)));
        mutex_unlock(&mutex);
        return -1;
    }
    pcb->local = *local;
    debugf("bound, id=%d, local=%s", id, ip_endpoint_ntop(&pcb->local, ep1, sizeof(ep1)));
    mutex_unlock(&mutex);
    return 0;
}

ssize_t
udp_sendto(int id, uint8_t *data, size_t len, struct ip_endpoint *foreign)
{
    struct udp_pcb *pcb;
    struct ip_endpoint local;
    struct ip_iface *iface;
    char addr[IP_ADDR_STR_LEN];
    uint32_t p;

    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        errorf("pcb not found, id=%d", id);
        mutex_unlock(&mutex);
        return -1;
    }
    local.addr = pcb->local.addr;
    if (local.addr == IP_ADDR_ANY) {
        iface = ip_route_get_iface(foreign->addr);
        if (!iface) {
            /*errorf("iface not found that can reach foreign address, addr=%s",
                ip_addr_ntop(foreign->addr, addr, sizeof(addr)));
            */
            mutex_unlock(&mutex);
            return -1;
        }
        local.addr = iface->unicast;
        //errorf("select local address, addr=%s", ip_addr_ntop(local.addr, addr, sizeof(addr)));
    }
    if (!pcb->local.port) {
        for (p = UDP_SOURCE_PORT_MIN; p <= UDP_SOURCE_PORT_MAX; p++) {
            if (!udp_pcb_select(local.addr, hton16(p))) {
                pcb->local.port = hton16(p);
                debugf("dynamic assign local port, port=%d", p);
                break;
            }
        }
        if (!pcb->local.port) {
            debugf("failed to dynamic assign local port, addr=%s", ip_addr_ntop(local.addr, addr, sizeof(addr)));
            mutex_unlock(&mutex);
            return -1;
        }
    }
    local.port = pcb->local.port;
    mutex_unlock(&mutex);
    return udp_output(&local, foreign, data, len);
}

int
udp_get_local(int id, struct ip_endpoint *local)
{
    struct udp_pcb *pcb;

    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        mutex_unlock(&mutex);
        return -1;
    }
    if (local != NULL)
        *local = pcb->local;
    mutex_unlock(&mutex);
    return 0;
}

ssize_t
udp_recvfrom(int id, uint8_t *buf, size_t size, struct ip_endpoint *foreign)
{
    struct udp_pcb *pcb;
    struct udp_queue_entry *entry;
    ssize_t len;
    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        errorf("pcb not found, id=%d", id);
        mutex_unlock(&mutex);
        return -1;
    }
    
    // Get socket timeout
    struct timeval *rcv_timeout = sock_get_timeout(id, SOCK_DGRAM, SO_RCVTIMEO);
    if (!rcv_timeout) {
        errorf("socket not found, id=%d", id);
        mutex_unlock(&mutex);
        return -1;
    }
    
    while (!(entry = queue_pop(&pcb->queue))) {
        struct timeval abs_timeout;
        if (sched_sleep(&pcb->ctx, &mutex, sock_get_timeout_abs(rcv_timeout, &abs_timeout)) == -1) {
            if (errno == ETIMEDOUT) {
                errorf("recv timeout");
            }
            else {
                errorf("interrupted");
                errno = EINTR;
            }
            mutex_unlock(&mutex);
            return -1;
        }

        if (pcb->state == UDP_PCB_STATE_CLOSING) {
            errorf("closed");
            udp_pcb_release(pcb);
            mutex_unlock(&mutex);
            return -1;
        }
    }
    mutex_unlock(&mutex);
    if (foreign) {
        *foreign = entry->foreign;
    }
    len = MIN(size, entry->len); /* truncate */
    memcpy(buf, entry + 1, len);
    memory_free(entry);
    return len;
}

int
udp_readable(int id)
{
    struct udp_pcb *pcb;
    mutex_lock(&mutex);
    pcb = udp_pcb_get(id);
    if (!pcb) {
        mutex_unlock(&mutex);
        return 0;
    }
    int readable = pcb->queue.num > 0;
    mutex_unlock(&mutex);
    return readable;
}

int
udp_poll_readable(int id)
{
    struct udp_pcb *pcb;
    int readable;

    if (pthread_mutex_trylock(&mutex) != 0) {
        return -1;
    }
    pcb = udp_pcb_get(id);
    if (!pcb) {
        pthread_mutex_unlock(&mutex);
        return 0;
    }
    readable = pcb->queue.num > 0 ? 1 : 0;
    pthread_mutex_unlock(&mutex);
    return readable;
}
