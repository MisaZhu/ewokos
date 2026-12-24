#ifndef _NETINET_TCP_H
#define _NETINET_TCP_H

/*
 * TCP-level socket options. The EwokOS netd stack has no Nagle algorithm,
 * so TCP_NODELAY is accepted and reported back by setsockopt/getsockopt
 * but does not change segment timing.
 */
#define TCP_NODELAY 0x01

#define TCP_KEEPIDLE 4
#define TCP_KEEPINTVL 5
#define TCP_KEEPCNT 6
#define TCP_USER_TIMEOUT 18
#define TCP_FASTOPEN_CONNECT 30

#endif /* _NETINET_TCP_H */
