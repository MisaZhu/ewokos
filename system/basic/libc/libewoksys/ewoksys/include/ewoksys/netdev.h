#ifndef EWOKSYS_NETDEV_H
#define EWOKSYS_NETDEV_H

/* Optional Ethernet RX batching, version 1. dev_cntl(QUERY) returns V1 as
 * one integer only when supported. A dev_read at OFFSET then returns up
 * to 16 [u16 little-endian length][Ethernet frame] records. Ordinary reads
 * retain their single-frame format. No global mode or reader state changes.
 */
#define NETDEV_RX_BATCH_QUERY 0x4e525800
#define NETDEV_RX_BATCH_V1    0x4e525801
/* Negative so an ordinary sequential reader cannot reach it by advancing. */
#define NETDEV_RX_BATCH_OFFSET (-NETDEV_RX_BATCH_V1)
#define NETDEV_FRAME_MAX     1514u
#define NETDEV_RX_BATCH_FRAMES 16u
#define NETDEV_RX_BATCH_BYTES (NETDEV_RX_BATCH_FRAMES * (2u + NETDEV_FRAME_MAX))

/* Optional link-generation query. dev_cntl(LINK_QUERY) returns one integer
 * that increments every time the link (re)becomes usable: 0 while it has
 * never come up. A device that does not implement it returns nothing and
 * the stack treats the link as permanently up. netd uses the transition to
 * re-announce its IP->MAC binding (gratuitous ARP) after a WLAN reconnect:
 * the association may land on a different AP/mesh node, and neighbours
 * whose tables still point at the old location cannot reach the station
 * until it transmits something. */
#define NETDEV_LINK_QUERY     0x4e4c4b00

#endif
