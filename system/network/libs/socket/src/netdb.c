/*
 * netdb.c - service/protocol name lookup and interface mapping for EwokOS.
 *
 * There is no /etc/services or /etc/protocols on EwokOS, so the common
 * IANA-assigned entries are compiled in as static tables.  Added for the
 * CPython _socket module (socket.getservbyname/getservbyport/getprotobyname,
 * socket.if_nametoindex/if_indextoname, socket.hstrerror).
 */

#include <netdb.h>
#include <netinet/in.h>
#include <net/if.h>
#include <string.h>
#include <errno.h>

struct serv_row {
    const char *name;
    int port;           /* host byte order */
    const char *proto;
};

static const struct serv_row services[] = {
    { "echo",      7,   "tcp" },
    { "echo",      7,   "udp" },
    { "discard",   9,   "tcp" },
    { "discard",   9,   "udp" },
    { "daytime",   13,  "tcp" },
    { "daytime",   13,  "udp" },
    { "ftp-data",  20,  "tcp" },
    { "ftp",       21,  "tcp" },
    { "ssh",       22,  "tcp" },
    { "telnet",    23,  "tcp" },
    { "smtp",      25,  "tcp" },
    { "domain",    53,  "tcp" },
    { "domain",    53,  "udp" },
    { "bootps",    67,  "udp" },
    { "bootpc",    68,  "udp" },
    { "tftp",      69,  "udp" },
    { "http",      80,  "tcp" },
    { "pop3",      110, "tcp" },
    { "nntp",      119, "tcp" },
    { "ntp",       123, "udp" },
    { "imap",      143, "tcp" },
    { "snmp",      161, "udp" },
    { "ldap",      389, "tcp" },
    { "https",     443, "tcp" },
    { "imaps",     993, "tcp" },
    { "pop3s",     995, "tcp" },
    { "socks",     1080, "tcp" },
    { "mysql",     3306, "tcp" },
    { "rdp",       3389, "tcp" },
    { "postgresql", 5432, "tcp" },
    { "http-alt",  8080, "tcp" },
};

static struct servent serv_result;

static struct servent *serv_fill(const struct serv_row *row) {
    serv_result.s_name = (char *)row->name;
    serv_result.s_aliases = NULL;
    serv_result.s_port = htons((unsigned short)row->port);
    serv_result.s_proto = (char *)row->proto;
    return &serv_result;
}

struct servent *getservbyname(const char *name, const char *proto) {
    size_t i;
    if (name == NULL)
        return NULL;
    for (i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        const struct serv_row *row = &services[i];
        if (strcmp(row->name, name) != 0)
            continue;
        if (proto != NULL && strcmp(row->proto, proto) != 0)
            continue;
        return serv_fill(row);
    }
    return NULL;
}

struct servent *getservbyport(int port, const char *proto) {
    size_t i;
    for (i = 0; i < sizeof(services) / sizeof(services[0]); i++) {
        const struct serv_row *row = &services[i];
        if (htons((unsigned short)row->port) != port)
            continue;
        if (proto != NULL && strcmp(row->proto, proto) != 0)
            continue;
        return serv_fill(row);
    }
    return NULL;
}

struct proto_row {
    const char *name;
    int proto;
};

static const struct proto_row protocols[] = {
    { "ip",     0 },
    { "icmp",   1 },
    { "igmp",   2 },
    { "tcp",    6 },
    { "udp",    17 },
    { "ipv6",   41 },
    { "gre",    47 },
    { "esp",    50 },
    { "ah",     51 },
    { "icmpv6", 58 },
    { "sctp",   132 },
    { "raw",    255 },
};

static struct protoent proto_result;

static struct protoent *proto_fill(const struct proto_row *row) {
    proto_result.p_name = (char *)row->name;
    proto_result.p_aliases = NULL;
    proto_result.p_proto = row->proto;
    return &proto_result;
}

struct protoent *getprotobyname(const char *name) {
    size_t i;
    if (name == NULL)
        return NULL;
    for (i = 0; i < sizeof(protocols) / sizeof(protocols[0]); i++) {
        if (strcmp(protocols[i].name, name) == 0)
            return proto_fill(&protocols[i]);
    }
    return NULL;
}

struct protoent *getprotobynumber(int proto) {
    size_t i;
    for (i = 0; i < sizeof(protocols) / sizeof(protocols[0]); i++) {
        if (protocols[i].proto == proto)
            return proto_fill(&protocols[i]);
    }
    return NULL;
}

const char *hstrerror(int err) {
    switch (err) {
    case 0:             return "Resolver Error 0 (no error)";
    case HOST_NOT_FOUND: return "Unknown host";
    case TRY_AGAIN:     return "Host name lookup failure";
    case NO_RECOVERY:   return "Unknown server error";
    case NO_DATA:       return "No address associated with name";
    default:            return "Unknown resolver error";
    }
}

/* Single-interface system: netd drives /dev/eth0, index 1. */
unsigned int if_nametoindex(const char *ifname) {
    if (ifname != NULL && strcmp(ifname, "eth0") == 0)
        return 1;
    errno = ENXIO;
    return 0;
}

char *if_indextoname(unsigned int ifindex, char *ifname) {
    if (ifindex != 1 || ifname == NULL) {
        errno = ENXIO;
        return NULL;
    }
    strncpy(ifname, "eth0", IF_NAMESIZE - 1);
    ifname[IF_NAMESIZE - 1] = '\0';
    return ifname;
}

/* Static single-entry list; if_freenameindex() has nothing to release. */
static struct if_nameindex if_list[] = {
    { 1, "eth0" },
    { 0, NULL },
};

struct if_nameindex *if_nameindex(void) {
    return if_list;
}

void if_freenameindex(struct if_nameindex *ptr) {
    (void)ptr;
}