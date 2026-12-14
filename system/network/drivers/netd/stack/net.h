#ifndef NET_H
#define NET_H

#include <stddef.h>
#include <stdint.h>
#include <sys/time.h>
#include <signal.h>

#ifndef IFNAMSIZ
#define IFNAMSIZ 16
#endif

#define NET_DEVICE_TYPE_NULL      0x0000
#define NET_DEVICE_TYPE_LOOPBACK  0x0001
#define NET_DEVICE_TYPE_ETHERNET  0x0002

#define NET_DEVICE_FLAG_UP        0x0001
#define NET_DEVICE_FLAG_LOOPBACK  0x0010
#define NET_DEVICE_FLAG_BROADCAST 0x0020
#define NET_DEVICE_FLAG_P2P       0x0040
#define NET_DEVICE_FLAG_NEED_ARP  0x0100

#define NET_DEVICE_ADDR_LEN 16

/*
 * transmit() return value for a *transient* failure that is not a hard link
 * error: the underlying device is momentarily unwritable (WiFi TX-credit
 * backpressure) or the link is not associated yet (early ARP/DHCP/broadcast
 * frames during bring-up). The frame was not sent, but the upper layers
 * (ARP/IP/TCP) will retransmit on their own, so net_device_output() logs it at
 * debug level instead of screaming a hard "device transmit failure" [E].
 * Plain hard failures keep returning -1.
 */
#define NET_DEVICE_TX_AGAIN (-2)

#define NET_DEVICE_IS_UP(x) ((x)->flags & NET_DEVICE_FLAG_UP)
#define NET_DEVICE_STATE(x) (NET_DEVICE_IS_UP(x) ? "up" : "down")

#define NET_IFACE_FAMILY_IP    1
#define NET_IFACE_FAMILY_IPV6  2

#define NET_IFACE(x) ((struct net_iface *)(x))

/* NOTE: use same value as the Ethernet types */
#define NET_PROTOCOL_TYPE_IP   0x0800
#define NET_PROTOCOL_TYPE_ARP  0x0806

#define NET_PROTOCOL_TYPE_RAW  0xFFFF
#define NTT_PROTOCOL_TYPE_IPV6 0x86dd

#define NET_IRQ_SHARED 0x0001

struct net_device; /* forward declaration */

struct net_iface {
    struct net_iface *next;
    struct net_device *dev;
    int family;
    /* depends on implementation of protocols. */
};

struct net_device_ops {
    int (*open)(struct net_device *dev);
    int (*close)(struct net_device *dev);
    int (*transmit)(struct net_device *dev, uint16_t type, const uint8_t *data, size_t len, const void *dst);
    int (*poll)(struct net_device *dev);
    /* Push any coalesced (batched) transmit frames to the device. Optional;
     * devices without TX batching leave this NULL. */
    int (*flush)(struct net_device *dev);
    /* Same as flush() but never blocks: one transmit attempt, no POLLOUT park,
     * no waiting for the device lock. For callers (the socket receive path)
     * that must not stall the interrupt loop's RX drain. Optional. */
    int (*tryflush)(struct net_device *dev);
};

struct net_device {
    struct net_device *next;
    struct net_iface *ifaces; /* NOTE: if you want to add/delete the entries after net_run(), you need to protect ifaces with a mutex. */
    unsigned int index;
    char name[IFNAMSIZ];
    uint16_t type;
    uint16_t mtu;
    uint16_t flags;
    uint16_t hlen; /* header length */
    uint16_t alen; /* address length */
    uint8_t addr[NET_DEVICE_ADDR_LEN];
    union {
        uint8_t peer[NET_DEVICE_ADDR_LEN];
        uint8_t broadcast[NET_DEVICE_ADDR_LEN];
    };
    struct net_device_ops *ops;
    void *priv;
};

extern struct net_device *
net_device_alloc(void (*setup)(struct net_device *dev));
extern int
net_device_register(struct net_device *dev);
extern int
net_device_add_iface(struct net_device *dev, struct net_iface *iface);
extern struct net_iface *
net_device_get_iface(struct net_device *dev, int family);
extern int
net_device_output(struct net_device *dev, uint16_t type, const uint8_t *data, size_t len, const void *dst);
extern void
net_tx_flush(void);
extern void
net_tx_tryflush(void);
extern struct net_device *
net_device_get_loopback(void);

extern int net_direct_dispatch;
extern int
net_input_handler(uint16_t type, const uint8_t *data, size_t len, struct net_device *dev);

extern int
net_input_enqueue(uint16_t type, const uint8_t *data, size_t len, struct net_device *dev);

extern int
net_protocol_register(const char *name, uint16_t type, void (*handler)(const uint8_t *data, size_t len, struct net_device *dev));
extern char *
net_protocol_name(uint16_t type);
extern int
net_protocol_handler(void);

extern int
net_timer_register(const char *name, struct timeval interval, void (*handler)(void));
extern int
net_timer_handler(void);
extern int
tcp_timer_due_us(void);

extern int
net_event_subscribe(int (*handler)(void *arg), void *arg);
extern int
net_event_handler(void);

extern void
intr_step(void);
extern void
intr_set_poll_fd(int fd);

extern int
net_interrupt(void);
extern int
net_run(void);
extern void
net_shutdown(void);
extern int
net_init(void);

#endif
