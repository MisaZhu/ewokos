#ifndef _NETINET_TCP_H
#define _NETINET_TCP_H

/*
 * TCP-level socket options. The EwokOS netd stack has no Nagle algorithm,
 * so TCP_NODELAY is accepted and reported back by setsockopt/getsockopt
 * but does not change segment timing.
 */
#define TCP_NODELAY 0x01

#endif /* netinet/tcp.h */