#ifndef LWS_SHIM_NETINET_IP_H
#define LWS_SHIM_NETINET_IP_H
/* EwokOS exposes the IPv4 socket options it supports through netinet/in.h;
 * the optional IP_* macros used by lws are absent and their code is
 * compiled out. */
#include <netinet/in.h>
#endif
