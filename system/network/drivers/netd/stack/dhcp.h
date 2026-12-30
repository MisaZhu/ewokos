#ifndef DHCP_H
#define DHCP_H

#include "net.h"

int dhcp_run(struct net_device *dev);
void dhcp_enable(struct net_device *dev, int on);
int dhcp_init(void);

#endif
