/*
 *  netdb.h - shim for EwokOS (host lookup lives in sys/socket.h)
 */

#ifndef NETDB_H
#define NETDB_H

#include <sys/socket.h>

#define AI_PASSIVE     0x0001
#define AI_CANONNAME   0x0002
#define AI_NUMERICHOST 0x0004
#define AI_NUMERICSERV 0x0008

#define NI_NUMERICHOST 0x0001
#define NI_NUMERICSERV 0x0002
#define NI_MAXHOST 1025
#define NI_MAXSERV 32

#define EAI_BADFLAGS  -1
#define EAI_NONAME    -2
#define EAI_AGAIN     -3
#define EAI_FAIL      -4
#define EAI_FAMILY    -6
#define EAI_SOCKTYPE  -7
#define EAI_SERVICE   -8
#define EAI_MEMORY    -10
#define EAI_OVERFLOW  -12

/* Legacy resolver error surface (gethostbyaddr etc.) */
extern int h_errno;
#define HOST_NOT_FOUND 1
#define TRY_AGAIN      2
#define NO_RECOVERY    3
#define NO_DATA        4

struct hostent *gethostbyaddr(const void *addr, socklen_t len, int type);

/* Service/protocol name lookup (static tables in src/netdb.c - EwokOS has no
 * /etc/services or /etc/protocols).  Added for the CPython _socket module. */
struct servent {
    char *s_name;
    char **s_aliases;
    int s_port;       /* network byte order */
    char *s_proto;
};

struct protoent {
    char *p_name;
    char **p_aliases;
    int p_proto;
};

struct servent *getservbyname(const char *name, const char *proto);
struct servent *getservbyport(int port, const char *proto);
struct protoent *getprotobyname(const char *name);
struct protoent *getprotobynumber(int proto);
const char *hstrerror(int err);

#endif /* NETDB_H */
