#ifndef ETHER_TAP_H
#define ETHER_TAP_H

#include "net.h"

extern struct net_device *
ether_tap_init(const char *name, const char *addr);

/* TEMP-STALL-TRACE: devcmd stat export of TX-batch counters. */
extern int
ether_tap_stat_dump(char *buf, int size);

#endif
