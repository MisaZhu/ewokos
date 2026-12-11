#ifndef EWOKOS_NET_IF_H
#define EWOKOS_NET_IF_H

/*
 * Interface name/index mapping.  EwokOS has a single network interface
 * (netd's /dev/eth0), so index 1 is "eth0" and nothing else exists; the
 * implementation lives in libsocket src/netdb.c.  Added for the CPython
 * _socket module (socket.if_nametoindex / socket.if_indextoname).
 */

#ifdef __cplusplus
extern "C" {
#endif

#define IF_NAMESIZE 16

unsigned int if_nametoindex(const char *ifname);
char *if_indextoname(unsigned int ifindex, char *ifname);

/* Interface enumeration; the list is terminated by an {0, NULL} entry. */
struct if_nameindex {
    unsigned int if_index;
    char *if_name;
};

struct if_nameindex *if_nameindex(void);
void if_freenameindex(struct if_nameindex *ptr);

#ifdef __cplusplus
}
#endif

#endif