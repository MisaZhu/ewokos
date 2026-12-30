#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <pthread.h>
#include "../platform.h"

#include "util.h"
#include "net.h"
#include "ether.h"
#include "arp.h"
#include "ip.h"

struct ip_protocol {
    struct ip_protocol *next;
    char name[16];
    uint8_t type;
    void (*handler)(const uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst, struct ip_iface *iface);
};

struct ip_route {
    struct ip_route *next;
    ip_addr_t network;
    ip_addr_t netmask;
    ip_addr_t nexthop;
    struct ip_iface *iface;
};

struct ip_hdr {
    uint8_t vhl;
    uint8_t tos;
    uint16_t total;
    uint16_t id;
    uint16_t offset;
    uint8_t ttl;
    uint8_t protocol;
    uint16_t sum;
    ip_addr_t src;
    ip_addr_t dst;
    uint8_t options[0];
};

const ip_addr_t IP_ADDR_ANY       = 0x00000000; /* 0.0.0.0 */
const ip_addr_t IP_ADDR_BROADCAST = 0xffffffff; /* 255.255.255.255 */

/* NOTE: if you want to add/delete the entries after net_run(), you need to protect these lists with a mutex. */
static struct ip_iface *ifaces;
static struct ip_protocol *protocols;
static struct ip_route *routes;

/*
 * Guards the `routes` and `ifaces` list *linkage* against concurrent access.
 *
 * netd runs IPC_MULTI_TASK: ip_output() (and thus ip_route_lookup()/
 * ip_iface_select()) executes on kernel IPC worker threads, while the DHCP
 * lease-change path (main protocol thread) calls ip_iface_update() ->
 * ip_route_add() to prepend a route AFTER net_run(). A bare prepend lets a
 * weakly-ordered (ARM/aarch64) reader observe the new `routes` head before
 * `route->next` is published -- a wild-pointer walk. ip_mutex is a LEAF lock:
 * it is only ever taken inside these list helpers and never held while
 * calling back into tcp/udp/arp, so the order stack-mutex -> ip_mutex stays
 * consistent and cannot invert. Route/iface nodes are immutable once
 * published and never freed, so callers may keep using a returned pointer
 * after the lock drops.
 */
static mutex_t ip_mutex = MUTEX_INITIALIZER;

int
ip_addr_pton(const char *p, ip_addr_t *n)
{
    char *sp, *ep;
    int idx;
    long ret;

    sp = (char *)p;
    for (idx = 0; idx < 4; idx++) {
        ret = strtoul(sp, &ep, 10);
        if (ret < 0 || ret > 255) {
            return -1;
        }
        if (ep == sp) {
            return -1;
        }
        if ((idx == 3 && *ep != '\0') || (idx != 3 && *ep != '.')) {
            return -1;
        }
        ((uint8_t *)n)[idx] = ret;
        sp = ep + 1;
    }
    return 0;
}

char *
ip_addr_ntop(const ip_addr_t n, char *p, size_t size)
{
    uint8_t *u8;

    u8 = (uint8_t *)&n;
    sprintf(p, "%d.%d.%d.%d", u8[0], u8[1], u8[2], u8[3]);
    return p;
}

int
ip_endpoint_pton(const char *p, struct ip_endpoint *n)
{
    char *sep;
    char addr[IP_ADDR_STR_LEN] = {};
    long int port;

    sep = strrchr(p, ':');
    if (!sep) {
        return -1;
    }
    memcpy(addr, p, sep - p);
    if (ip_addr_pton(addr, &n->addr) == -1) {
        return -1;
    }
    port = strtoul(sep+1, NULL, 10);
    if (port <= 0 || port > UINT16_MAX) {
        return -1;
    }
    n->port = hton16(port);
    return 0;
}

char *
ip_endpoint_ntop(const struct ip_endpoint *n, char *p, size_t size)
{
    size_t offset;

    ip_addr_ntop(n->addr, p, size);
    offset = strlen(p);
    sprintf(p + offset,  ":%d", ntoh16(n->port));
    return p;
}

void
ip_dump(const uint8_t *data, size_t len)
{
#ifdef NET_DEBUG
    struct ip_hdr *hdr;
    uint8_t v, hl, hlen;
    uint16_t total, offset;
    char addr[IP_ADDR_STR_LEN];

    hdr = (struct ip_hdr *)data;
    v = (hdr->vhl & 0xf0) >> 4;
    hl = hdr->vhl & 0x0f;
    hlen = hl << 2;
    slog("        vhl: 0x%02x [v: %u, hl: %u (%u)]\n", hdr->vhl, v, hl, hlen);
    slog("        tos: 0x%02x\n", hdr->tos);
    total = ntoh16(hdr->total);
    slog("      total: %u (payload: %u)\n", total, total - hlen);
    slog("         id: %u\n", ntoh16(hdr->id));
    offset = ntoh16(hdr->offset);
    slog("     offset: 0x%04x [flags=%x, offset=%u]\n", offset, (offset & 0xe000) >> 13, offset & 0x1fff);
    slog("        ttl: %u\n", hdr->ttl);
    slog("   protocol: %u (%s)\n", hdr->protocol, ip_protocol_name(hdr->protocol));
    slog("        sum: 0x%04x (0x%04x)\n", ntoh16(hdr->sum), ntoh16(cksum16((uint16_t *)data, hlen, -hdr->sum)));
    slog("        src: %s\n", ip_addr_ntop(hdr->src, addr, sizeof(addr)));
    slog("        dst: %s\n", ip_addr_ntop(hdr->dst, addr, sizeof(addr)));
#ifdef HEXDUMP
    hexdump(stderr, data, len);
#endif
#endif
}

static struct ip_route *
ip_route_alloc_node(ip_addr_t network, ip_addr_t netmask, ip_addr_t nexthop, struct ip_iface *iface)
{
    struct ip_route *route;

    route = memory_alloc(sizeof(*route));
    if (!route) {
        errorf("memory_alloc() failure");
        return NULL;
    }
    route->network = network;
    route->netmask = netmask;
    route->nexthop = nexthop;
    route->iface = iface;
    route->next = NULL;
    return route;
}

/* NOTE: must not be call after net_run() */
static struct ip_route *
ip_route_add(ip_addr_t network, ip_addr_t netmask, ip_addr_t nexthop, struct ip_iface *iface)
{
    struct ip_route *route;
    char addr1[IP_ADDR_STR_LEN];
    char addr2[IP_ADDR_STR_LEN];
    char addr3[IP_ADDR_STR_LEN];
    char addr4[IP_ADDR_STR_LEN];

    route = ip_route_alloc_node(network, netmask, nexthop, iface);
    if (!route)
        return NULL;
    /* Publish atomically: see ip_mutex. A concurrent lock-free-unsafe reader
     * on an IPC worker must never see the new head before route->next. */
    mutex_lock(&ip_mutex);
    route->next = routes;
    routes = route;
    mutex_unlock(&ip_mutex);
    infof("network=%s, netmask=%s, nexthop=%s, iface=%s dev=%s",
        ip_addr_ntop(route->network, addr1, sizeof(addr1)),
        ip_addr_ntop(route->netmask, addr2, sizeof(addr2)),
        ip_addr_ntop(route->nexthop, addr3, sizeof(addr3)),
        ip_addr_ntop(route->iface->unicast, addr4, sizeof(addr4)),
        NET_IFACE(iface)->dev->name
    );
    return route;
}

/* Replace every route owned by iface with net_route/gw_route under one
 * ip_mutex hold. Unlinked nodes are intentionally not freed: a concurrent
 * ip_output() may still be reading a route it fetched before the swap. */
static void
ip_route_replace_iface(struct ip_iface *iface, struct ip_route *net_route,
        struct ip_route *gw_route)
{
    struct ip_route **pp;

    mutex_lock(&ip_mutex);
    pp = &routes;
    while (*pp) {
        if ((*pp)->iface == iface) {
            *pp = (*pp)->next;
        } else {
            pp = &(*pp)->next;
        }
    }
    if (gw_route) {
        gw_route->next = routes;
        routes = gw_route;
    }
    if (net_route) {
        net_route->next = routes;
        routes = net_route;
    }
    mutex_unlock(&ip_mutex);
}

static struct ip_route *
ip_route_lookup(ip_addr_t dst)
{
    struct ip_route *route, *candidate = NULL;

    mutex_lock(&ip_mutex);
    for (route = routes; route; route = route->next) {
        if ((dst & route->netmask) == route->network) {
            if (!candidate || candidate->netmask < route->netmask) {
                candidate = route;
            }
        }
    }
    mutex_unlock(&ip_mutex);
    /* Route nodes are immutable once published and never freed, so the
     * caller may keep dereferencing `candidate` after the lock drops. */
    return candidate;
}

/* NOTE: must not be call after net_run() */
int
ip_route_set_default_gateway(struct ip_iface *iface, const char *gateway)
{
    ip_addr_t gw;

    if (ip_addr_pton(gateway, &gw) == -1) {
        errorf("ip_addr_pton() failure, addr=%s", gateway);
        return -1;
    }
    if (!ip_route_add(IP_ADDR_ANY, IP_ADDR_ANY, gw, iface)) {
        errorf("ip_route_add() failure");
        return -1;
    }
    return 0;
}

struct ip_iface *
ip_route_get_iface(ip_addr_t dst)
{
    struct ip_route *route;

    route = ip_route_lookup(dst);
    if (!route) {
        return NULL;
    }
    return route->iface;
}

struct ip_iface *
ip_iface_alloc(const char *unicast, const char *netmask)
{
    struct ip_iface *iface;

    iface = memory_alloc(sizeof(*iface));
    if (!iface) {
        errorf("memory_alloc() failure");
        return NULL;
    }
    NET_IFACE(iface)->family = NET_IFACE_FAMILY_IP;
    if (ip_addr_pton(unicast, &iface->unicast) == -1) {
        errorf("ip_addr_pton() failure, addr=%s", unicast);
        memory_free(iface);
        return NULL;
    }
    if (ip_addr_pton(netmask, &iface->netmask) == -1) {
        errorf("ip_addr_pton() failure, addr=%s", netmask);
        memory_free(iface);
        return NULL;
    }
    iface->broadcast = (iface->unicast & iface->netmask) | ~iface->netmask;
    return iface;
}

int
ip_iface_configure(struct ip_iface *iface, uint32_t ipaddr, uint32_t netmask, uint32_t gateway)
{
    struct ip_route *net_route;
    struct ip_route *gw_route;

    if (iface == NULL || ipaddr == IP_ADDR_ANY || netmask == IP_ADDR_ANY)
        return -1;

    net_route = ip_route_alloc_node(ipaddr & netmask, netmask,
            IP_ADDR_ANY, iface);
    if (!net_route) {
        errorf("ip_route_alloc_node() failure for network route");
        return -1;
    }
    gw_route = NULL;
    if (gateway != IP_ADDR_ANY) {
        gw_route = ip_route_alloc_node(IP_ADDR_ANY, IP_ADDR_ANY,
                gateway, iface);
        if (!gw_route) {
            errorf("ip_route_alloc_node() failure for default gateway");
            memory_free(net_route);
            return -1;
        }
    }

    iface->unicast = ipaddr;
    iface->netmask = netmask;
    iface->broadcast = (iface->unicast & iface->netmask) | ~iface->netmask;
    iface->gateway = gateway;
    ip_route_replace_iface(iface, net_route, gw_route);

    /*
     * The lease may have been reused from a previous owner, or the board may
     * have moved to a different port/VLAN, so the neighbour cache upstream
     * can still map this address to an old MAC.  Announce the binding and
     * prime the gateway entry right away instead of waiting for the first
     * ping to expose the stale cache.
     */
    arp_announce(NET_IFACE(iface));
    if (gateway != IP_ADDR_ANY) {
        uint8_t ha[ETHER_ADDR_LEN];
        int ret;

        ret = arp_resolve(NET_IFACE(iface), gateway, ha);
        if (ret == ARP_RESOLVE_ERROR)
            errorf("gateway ARP resolve failed");
        else if (ret == ARP_RESOLVE_FOUND) {
            /* cached from an earlier link/lease: revalidate the MAC now */
            arp_probe(NET_IFACE(iface), gateway);
        }
    }

    return 0;
}

// Keep the function signature aligned with the implementation.
int ip_iface_update(struct ip_iface *iface, uint32_t ipaddr, uint32_t netmask, uint32_t gateway){
    return ip_iface_configure(iface, ipaddr, netmask, gateway);
}

/* Drop the interface address and all of its routes; used when switching
 * back to DHCP so the old static address cannot keep answering traffic
 * while the lease is being negotiated. */
void
ip_iface_clear(struct ip_iface *iface)
{
    if (iface == NULL)
        return;
    iface->unicast = IP_ADDR_ANY;
    iface->netmask = IP_ADDR_ANY;
    iface->broadcast = IP_ADDR_ANY;
    iface->gateway = IP_ADDR_ANY;
    ip_route_replace_iface(iface, NULL, NULL);
}

/* NOTE: must not be call after net_run() */
int
ip_iface_register(struct net_device *dev, struct ip_iface *iface)
{
    char addr1[IP_ADDR_STR_LEN];
    char addr2[IP_ADDR_STR_LEN];
    char addr3[IP_ADDR_STR_LEN];
    if (net_device_add_iface(dev, NET_IFACE(iface)) == -1) {
        errorf("net_device_add_iface() failure");
        return -1;
    }
    if (!ip_route_add(iface->unicast & iface->netmask, iface->netmask, IP_ADDR_ANY, iface)) {
        errorf("ip_route_add() failure");
        return -1;
    }
    mutex_lock(&ip_mutex);
    iface->next = ifaces;
    ifaces = iface;
    mutex_unlock(&ip_mutex);
    infof("registered: dev=%s, unicast=%s, netmask=%s, broadcast=%s",
        dev->name,
        ip_addr_ntop(iface->unicast, addr1, sizeof(addr1)),
        ip_addr_ntop(iface->netmask, addr2, sizeof(addr2)),
        ip_addr_ntop(iface->broadcast, addr3, sizeof(addr3)));
    return 0;
}

struct ip_iface *
ip_iface_select(ip_addr_t addr)
{
    struct ip_iface *entry;

    mutex_lock(&ip_mutex);
    for (entry = ifaces; entry; entry = entry->next) {
        if (entry->unicast == addr) {
            break;
        }
    }
    mutex_unlock(&ip_mutex);
    return entry;
}

struct ip_iface *
ip_iface_itor(struct ip_iface *priv)
{
    struct ip_iface *entry;

    mutex_lock(&ip_mutex);
    if(priv == NULL) {
        entry = ifaces;
    } else {
        entry = NULL;
        for (struct ip_iface *e = ifaces; e; e = e->next) {
            if(e == priv) {
                entry = e->next;
                break;
            }
        }
    }
    mutex_unlock(&ip_mutex);
    return entry;
}

/* ------------------------------------------------------------------ */
/* IP fragment reassembly (RFC 815)                                    */
/* ------------------------------------------------------------------ */

#define IP_FRAG_TIMEOUT_SECS 30
#define IP_FRAG_ENTRIES_MAX  64
#define IP_FRAG_SWEEP_SECS   2

static void ip_input(const uint8_t *data, size_t len, struct net_device *dev);

struct ip_frag_piece {
    struct ip_frag_piece *next;
    uint16_t off;               /* payload offset in the reassembled datagram */
    uint16_t len;
    uint8_t data[0];
};

struct ip_frag {
    struct ip_frag *next;
    ip_addr_t src;
    ip_addr_t dst;
    uint16_t id;
    uint8_t protocol;
    uint16_t hlen;              /* IP header length of the datagram */
    uint8_t have_first;         /* fragment with offset 0 arrived */
    uint8_t hdr[IP_HDR_SIZE_MAX];
    uint16_t total_payload;     /* payload length; valid once MF=0 fragment arrived */
    struct ip_frag_piece *pieces;   /* sorted by off */
    struct timeval stamp;
};

static struct ip_frag *ip_frags;

static void
ip_frag_table_drop(struct ip_frag *f)
{
    struct ip_frag_piece *p, *n;
    for (p = f->pieces; p; p = n) {
        n = p->next;
        memory_free(p);
    }
    memory_free(f);
}

static void
ip_frag_reap_expired(void)
{
    struct ip_frag **pp, *f;
    struct timeval now, diff;

    gettimeofday(&now, NULL);
    pp = &ip_frags;
    while (*pp) {
        f = *pp;
        timersub(&now, &f->stamp, &diff);
        if (diff.tv_sec >= IP_FRAG_TIMEOUT_SECS) {
            *pp = f->next;
            ip_frag_table_drop(f);
            continue;
        }
        pp = &f->next;
    }
}

static struct ip_frag *
ip_frag_table_find(ip_addr_t src, ip_addr_t dst, uint16_t id, uint8_t protocol)
{
    struct ip_frag *f;
    for (f = ip_frags; f; f = f->next) {
        if (f->src == src && f->dst == dst && f->id == id && f->protocol == protocol) {
            return f;
        }
    }
    return NULL;
}

static struct ip_frag *
ip_frag_table_alloc(ip_addr_t src, ip_addr_t dst, uint16_t id, uint8_t protocol)
{
    struct ip_frag *f;
    int count = 0;
    struct ip_frag **pp;

    ip_frag_reap_expired();

    for (f = ip_frags; f; f = f->next) {
        count++;
    }
    if (count >= IP_FRAG_ENTRIES_MAX) {
        /* table full: drop the oldest (tail) entry */
        pp = &ip_frags;
        while ((*pp)->next) {
            pp = &(*pp)->next;
        }
        f = *pp;
        *pp = NULL;
        ip_frag_table_drop(f);
    }

    f = memory_alloc(sizeof(*f));
    if (!f) {
        errorf("memory_alloc() failure");
        return NULL;
    }
    f->src = src;
    f->dst = dst;
    f->id = id;
    f->protocol = protocol;
    gettimeofday(&f->stamp, NULL);
    f->next = ip_frags;
    ip_frags = f;
    return f;
}

/*
 * Insert the fragment's payload range into the sorted (by off) piece list.
 * Overlaps are allowed; ip_frag_complete()/ip_frag_build() walk the sorted
 * list with a fill cursor, so duplicate/overlapping fragments are harmless.
 */
static int
ip_frag_piece_add(struct ip_frag *f, uint16_t off, uint16_t len, const uint8_t *data)
{
    struct ip_frag_piece *piece, **pp;

    piece = memory_alloc(sizeof(*piece) + len);
    if (!piece) {
        errorf("memory_alloc() failure");
        return -1;
    }
    piece->off = off;
    piece->len = len;
    memcpy(piece->data, data, len);

    if (off == 0) {
        f->have_first = 1;
    }

    pp = &f->pieces;
    while (*pp && (*pp)->off < off) {
        pp = &(*pp)->next;
    }
    piece->next = *pp;
    *pp = piece;
    gettimeofday(&f->stamp, NULL);
    return 0;
}

/* 1 when every payload byte of [0, total_payload) is covered */
static int
ip_frag_complete(const struct ip_frag *f)
{
    struct ip_frag_piece *p;
    uint32_t cursor = 0;

    if (!f->have_first || f->total_payload == 0) {
        return 0;
    }
    for (p = f->pieces; p; p = p->next) {
        if (p->off > cursor) {
            return 0; /* gap */
        }
        if ((uint32_t)p->off + p->len > cursor) {
            cursor = (uint32_t)p->off + p->len;
        }
        if (cursor >= f->total_payload) {
            return 1;
        }
    }
    return 0;
}

/*
 * Build the reassembled datagram and deliver it through ip_input() again
 * (the rebuilt header has offset=0 / MF=0, so it is not re-fragmented).
 */
static void
ip_frag_build(struct ip_frag *f, struct net_device *dev)
{
    uint8_t *buf;
    struct ip_hdr *hdr;
    struct ip_frag_piece *p;
    uint32_t filled = 0;
    uint32_t s, e;
    size_t total;

    total = f->hlen + f->total_payload;
    buf = memory_alloc(total);
    if (!buf) {
        errorf("memory_alloc() failure");
        return;
    }
    memcpy(buf, f->hdr, f->hlen);
    hdr = (struct ip_hdr *)buf;
    hdr->total = hton16(total);
    hdr->offset = 0; /* clear MF, offset */
    hdr->sum = 0;
    hdr->sum = cksum16((uint16_t *)buf, f->hlen, 0);

    for (p = f->pieces; p; p = p->next) {
        s = p->off;
        if (s < filled) {
            s = filled;
        }
        e = (uint32_t)p->off + p->len;
        if (e > f->total_payload) {
            e = f->total_payload;
        }
        if (e > s) {
            memcpy(buf + f->hlen + s, p->data + (s - p->off), e - s);
            filled = e;
        }
    }
    ip_input(buf, total, dev);
    memory_free(buf);
}

/*
 * Handle an inbound fragmented datagram. Returns 1 if a full datagram was
 * reassembled and handed back to ip_input(), 0 if the fragment was queued.
 */
static int
ip_frag_input(const struct ip_hdr *hdr, size_t len, struct net_device *dev)
{
    struct ip_frag *f;
    uint16_t hlen, off_field;
    uint32_t off;
    uint16_t plen;
    int is_last;

    hlen = (hdr->vhl & 0x0f) << 2;
    off_field = ntoh16(hdr->offset);
    off = (uint32_t)(off_field & 0x1fff) << 3;
    plen = (uint16_t)(len - hlen);
    is_last = !(off_field & 0x2000);

    if (len < IP_HDR_SIZE_MIN || len < hlen) {
        errorf("invalid fragment, len=%zu, hlen=%u", len, hlen);
        return 0;
    }
    if (off + plen > IP_TOTAL_SIZE_MAX - hlen) {
        errorf("fragment out of range, off=%u, plen=%u", off, plen);
        return 0;
    }

    f = ip_frag_table_find(hdr->src, hdr->dst, ntoh16(hdr->id), hdr->protocol);
    if (!f) {
        f = ip_frag_table_alloc(hdr->src, hdr->dst, ntoh16(hdr->id), hdr->protocol);
        if (!f) {
            return 0;
        }
    } else {
        gettimeofday(&f->stamp, NULL);
    }

    if (off == 0) {
        /* first fragment carries the full IP header */
        f->hlen = hlen;
        memcpy(f->hdr, hdr, hlen);
    }
    if (is_last) {
        f->total_payload = (uint16_t)(off + plen);
    }

    if (ip_frag_piece_add(f, (uint16_t)off, plen, (const uint8_t *)hdr + hlen) == -1) {
        return 0;
    }

    if (ip_frag_complete(f)) {
        struct ip_frag **pp;
        for (pp = &ip_frags; *pp; pp = &(*pp)->next) {
            if (*pp == f) {
                *pp = f->next;
                break;
            }
        }
        ip_frag_build(f, dev);
        /* pieces were freed by ip_frag_build()'s caller below */
        struct ip_frag_piece *p, *pn;
        for (p = f->pieces; p; p = pn) {
            pn = p->next;
            memory_free(p);
        }
        memory_free(f);
        return 1;
    }
    return 0;
}

static void
ip_frag_sweep(void)
{
    if (ip_frags) {
        ip_frag_reap_expired();
    }
}

static void
ip_input(const uint8_t *data, size_t len, struct net_device *dev)
{
    struct ip_hdr *hdr;
    uint8_t v;
    uint16_t hlen, total, offset;
    struct ip_iface *iface;
    char addr[IP_ADDR_STR_LEN];
    struct ip_protocol *proto;
    if (len < IP_HDR_SIZE_MIN) {
        errorf("too short");
        return;
    }
    hdr = (struct ip_hdr *)data;
    v = hdr->vhl >> 4;
    if (v != IP_VERSION_IPV4) {
        errorf("ip version error: v=%u", v);
        return;
    }
    hlen = (hdr->vhl & 0x0f) << 2;
    if (hlen < IP_HDR_SIZE_MIN || len < hlen) {
        errorf("header length error: hlen=%u, len=%zu", hlen, len);
        return;
    }
    total = ntoh16(hdr->total);
    if (total < hlen) {
        errorf("total/header length mismatch: total=%u, hlen=%u", total, hlen);
        return;
    }
    if (len < total) {
        errorf("total length error: total=%u, len=%zu", total, len);
        return;
    }
    if (cksum16((uint16_t *)hdr, hlen, 0) != 0) {
        errorf("checksum error: sum=0x%04x, verify=0x%04x", ntoh16(hdr->sum), ntoh16(cksum16((uint16_t *)hdr, hlen, -hdr->sum)));
        return;
    }
    offset = ntoh16(hdr->offset);
    if (offset & 0x2000 || offset & 0x1fff) {
        /* fragmented datagram: reassemble (RFC 815) */
        ip_frag_input(hdr, len, dev);
        return;
    }
    iface = (struct ip_iface *)net_device_get_iface(dev, NET_IFACE_FAMILY_IP);
    if (!iface) {
        /* iface is not registered to the device */
        return;
    }
    if (hdr->dst != iface->unicast) {
        if (hdr->dst != iface->broadcast && hdr->dst != IP_ADDR_BROADCAST) {
            /* for other host */
            return;
        }
    }
    debugf("dev=%s, iface=%s, protocol=%s(0x%02x), len=%u",
        dev->name, ip_addr_ntop(iface->unicast, addr, sizeof(addr)), ip_protocol_name(hdr->protocol), hdr->protocol, total);
    ip_dump(data, total);
    for (proto = protocols; proto; proto = proto->next) {
        if (proto->type == hdr->protocol) {
            proto->handler((uint8_t *)hdr + hlen, total - hlen, hdr->src, hdr->dst, iface);
            return;
        }
    }
    /* unsupported protocol */
}

static int
ip_output_device(struct ip_iface *iface, const uint8_t *data, size_t len, ip_addr_t dst)
{
    uint8_t hwaddr[NET_DEVICE_ADDR_LEN] = {};

    if (NET_IFACE(iface)->dev->flags & NET_DEVICE_FLAG_NEED_ARP) {
        if (dst == iface->broadcast || dst == IP_ADDR_BROADCAST) {
            memcpy(hwaddr, NET_IFACE(iface)->dev->broadcast, NET_IFACE(iface)->dev->alen);
        } else {
            /*
             * NEVER wait here for the ARP reply.
             *
             * This used to spin up to 3s (300 x 10ms) while calling
             * intr_poll_once() + net_protocol_handler() from the caller's
             * thread. Every caller reaches this point with the TCP or UDP
             * stack mutex held, so the re-entrant protocol dispatch could
             * take that same non-recursive mutex again and deadlock the
             * thread for good; and even without the deadlock it froze the IPC
             * dispatch thread (accept()/recv()) and the protocol/timer thread
             * (which is what re-sends DHCP DISCOVER) for seconds at a time.
             *
             * Hand the datagram over to the ARP layer instead: it is sent as
             * soon as the reply arrives, which is what a normal neighbour
             * queue does.
             */
            int ret = arp_resolve(NET_IFACE(iface), dst, hwaddr);
            if (ret == ARP_RESOLVE_ERROR) {
                char addr[IP_ADDR_STR_LEN];
                errorf("arp resolve error, dst=%s", ip_addr_ntop(dst, addr, sizeof(addr)));
                return -1;
            }
            if (ret != ARP_RESOLVE_FOUND) {
                if (arp_pending_push(NET_IFACE(iface), dst, data, len) == 0) {
                    return 0;
                }
                /* raced with the reply: one more lookup, then give up */
                if (arp_resolve(NET_IFACE(iface), dst, hwaddr) != ARP_RESOLVE_FOUND) {
                    char addr[IP_ADDR_STR_LEN];
                    errorf("arp unresolved, dst=%s", ip_addr_ntop(dst, addr, sizeof(addr)));
                    return -1;
                }
            }
        }
    }
    TRACE();
    return net_device_output(NET_IFACE(iface)->dev, NET_PROTOCOL_TYPE_IP, data, len, hwaddr);
}

static ssize_t
ip_output_core(struct ip_iface *iface, uint8_t protocol, const uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst, ip_addr_t nexthop, uint16_t id, uint16_t offset, size_t headroom)
{
    struct ip_hdr *hdr;
    uint16_t hlen, total;
    char addr[IP_ADDR_STR_LEN];
    uint8_t sbuf[2048];
    uint8_t *buf;
    hlen = sizeof(*hdr);
    total = hlen + len;
    /*
     * A caller that already left hlen bytes of writable headroom in front of
     * its payload gets the header prepended in place; otherwise the datagram
     * is assembled in a scratch buffer as before. The in-place path removes a
     * full-payload copy from every outgoing packet.
     */
    if (headroom >= hlen) {
        buf = (uint8_t *)data - hlen;
    } else if (total <= sizeof(sbuf)) {
        buf = sbuf;
    } else {
        buf = memory_alloc(total);
        if(!buf)
            return -1;
    }

    hdr = (struct ip_hdr *)buf;
    hdr->vhl = (IP_VERSION_IPV4 << 4) | (hlen >> 2);
    hdr->tos = 0;
    hdr->total = hton16(total);
    hdr->id = hton16(id);
    hdr->offset = hton16(offset);
    hdr->ttl = 0xff;
    hdr->protocol = protocol;
    hdr->sum = 0;
    hdr->src = src;
    hdr->dst = dst;
    hdr->sum = cksum16((uint16_t *)hdr, hlen, 0); /* don't convert byteorder */
    if (headroom < hlen)
        memcpy(hdr+1, data, len);
    /*errorf("dev=%s, iface=%s, protocol=%s(0x%02x), len=%u",
        NET_IFACE(iface)->dev->name, ip_addr_ntop(iface->unicast, addr, sizeof(addr)), ip_protocol_name(protocol), protocol, total);
    */
    ip_dump(buf, total);

    int ret = ip_output_device(iface, buf, total, nexthop);
    if (buf != sbuf && headroom < hlen)
        memory_free(buf);
    TRACE();
    return ret;
}

static uint16_t
ip_generate_id(void)
{
    /*
     * uint32_t, not uint16_t: GCC lowers __sync_fetch_and_add on a 16-bit
     * operand to the out-of-line __sync_fetch_and_add_2 helper, which libgloss
     * does not provide for the ARMv5 baseline (lego.ev3) - only the 32-bit _4
     * family exists there (ARMv7+ inlines it as ldrexh/strexh, so those builds
     * never emit the _2 symbol). The value is truncated to 16 bits for the
     * header below anyway, so a wider counter yields the identical on-wire id
     * sequence while using the atomic helper that is actually available.
     */
    static uint32_t id = 128;
    /*
     * ip_output() runs concurrently on IPC worker threads (TCP under the tcp
     * mutex, UDP/ICMP/raw under a *different* mutex or none) and on the main
     * protocol thread, so a bare id++ is a data race that can hand two
     * datagrams the same IP id. Harmless while fragments are rejected, but
     * make the shared counter atomic so it stays correct if fragmentation is
     * ever added.
     */
    return (uint16_t)__sync_fetch_and_add(&id, 1);
}

static ssize_t ip_output_common(uint8_t protocol, uint8_t *data, size_t len,
        ip_addr_t src, ip_addr_t dst, size_t headroom);

ssize_t
ip_output_prepend(uint8_t protocol, uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst)
{
    return ip_output_common(protocol, data, len, src, dst, sizeof(struct ip_hdr));
}

ssize_t
ip_output(uint8_t protocol, const uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst)
{
    return ip_output_common(protocol, data, len, src, dst, 0);
}

static ssize_t
ip_output_common(uint8_t protocol, uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst, size_t headroom)
{
    struct ip_route *route;
    struct ip_iface *iface;
    char addr[IP_ADDR_STR_LEN];
    char addr2[IP_ADDR_STR_LEN];
    ip_addr_t nexthop;
    uint16_t id;

    if (src == IP_ADDR_ANY && dst == IP_ADDR_BROADCAST) {
        errorf("source address is required for broadcast addresses");
        return -1;
    }

    route = ip_route_lookup(dst);
    if (!route) {
        errorf("no route to host, addr=%s", ip_addr_ntop(dst, addr, sizeof(addr)));
        return -1;
    }

    iface = route->iface;
    nexthop = (route->nexthop != IP_ADDR_ANY) ? route->nexthop : dst;

    /*
     * Check if destination is one of our own interface addresses.
     * If so, route to loopback interface to avoid ARP resolution failure.
     * Keep the original source address from the route interface.
     */
    /*
     * Honor an explicit source address from upper layers (TCP/UDP PCBs keep
     * their own local address). Falling back to the route interface address is
     * only correct for wildcard/raw sends.
     */
    ip_addr_t src_addr = (src != IP_ADDR_ANY) ? src : iface->unicast;
    struct ip_iface *local_iface = ip_iface_select(dst);
    
    char addr3[IP_ADDR_STR_LEN];
    debugf("ip_output: dst=%s, nexthop=%s, route_iface=%s, local_iface=%p, loopback=%d",
        ip_addr_ntop(dst, addr, sizeof(addr)),
        ip_addr_ntop(nexthop, addr3, sizeof(addr3)),
        ip_addr_ntop(iface->unicast, addr2, sizeof(addr2)),
        local_iface,
        (NET_IFACE(iface)->dev->flags & NET_DEVICE_FLAG_LOOPBACK) ? 1 : 0);
    
    if (local_iface && !(NET_IFACE(iface)->dev->flags & NET_DEVICE_FLAG_LOOPBACK)) {
        /* Find loopback interface */
        struct net_device *loopback_dev = net_device_get_loopback();
        if (loopback_dev) {
            struct net_iface *loopback_net_iface = net_device_get_iface(loopback_dev, NET_IFACE_FAMILY_IP);
            if (loopback_net_iface) {
                iface = (struct ip_iface *)loopback_net_iface;
                nexthop = dst;
                debugf("routing to loopback for local address %s", ip_addr_ntop(dst, addr, sizeof(addr)));
            }
        }
    }
    if (NET_IFACE(iface)->dev->mtu < IP_HDR_SIZE_MIN + len) {
        /* Datagram exceeds the output MTU: fragment it (DF is never set by
         * this stack, so fragmentation is always permitted). Each fragment
         * carries a payload that is a multiple of 8 bytes except the last. */
        size_t mtu = NET_IFACE(iface)->dev->mtu;
        size_t frag_payload;
        size_t off;
        ssize_t ret = 0;

        if (mtu < IP_HDR_SIZE_MIN + 8) {
            errorf("mtu too small for fragmentation, mtu=%zu", mtu);
            return -1;
        }
        frag_payload = (mtu - IP_HDR_SIZE_MIN) & ~7U;
        for (off = 0; off < len; off += frag_payload) {
            size_t chunk = len - off;
            uint16_t field;
            if (chunk > frag_payload) {
                chunk = frag_payload;
            }
            field = (uint16_t)((off / 8) | ((off + chunk < len) ? 0x2000 : 0));
            if (ip_output_core(iface, protocol, data + off, chunk,
                               src_addr, dst, nexthop, id, field, headroom) == -1) {
                ret = -1;
                break;
            }
        }
        return ret == 0 ? (ssize_t)len : ret;
    }
    id = ip_generate_id();
    if (ip_output_core(iface, protocol, data, len, src_addr, dst, nexthop, id, 0, headroom) == -1) {
        TRACE(); 
        //errorf("ip_output_core() failure");
        return -1;
    }
    TRACE();
    return len;
}

/* NOTE: must not be call after net_run() */
int
ip_protocol_register(const char *name, uint8_t type, void (*handler)(const uint8_t *data, size_t len, ip_addr_t src, ip_addr_t dst, struct ip_iface *iface))
{
    struct ip_protocol *entry;

    for (entry = protocols; entry; entry = entry->next) {
        if (entry->type == type) {
            errorf("already exists, type=%s(0x%02x), exist=%s(0x%02x)", name, type, entry->name, entry->type);
            return -1;
        }
    }

    entry = memory_alloc(sizeof(*entry));
    if (!entry) {
        errorf("memory_alloc() failure");
        return -1;
    }
    strncpy(entry->name, name, sizeof(entry->name)-1);
    entry->type = type;
    entry->handler = handler;
    entry->next = protocols;
    protocols = entry;
    infof("registered, type=%s(0x%02x)", entry->name, entry->type);
    return 0;
}

char *
ip_protocol_name(uint8_t type)
{
    struct ip_protocol *entry;

    for (entry = protocols; entry; entry = entry->next) {
        if (entry->type == type) {
            return entry->name;
        }
    }
    return "UNKNOWN";
}

int
ip_init(void)
{
    struct timeval iv;

    if (net_protocol_register("IP", NET_PROTOCOL_TYPE_IP, ip_input) == -1) {
        errorf("net_protocol_register() failure");
        return -1;
    }
    /* Periodic sweep of expired fragment-reassembly entries */
    iv.tv_sec = IP_FRAG_SWEEP_SECS;
    iv.tv_usec = 0;
    net_timer_register("ipfrag", iv, ip_frag_sweep);
    return 0;
}
