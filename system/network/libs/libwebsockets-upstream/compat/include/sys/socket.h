#ifndef LWS_SHIM_SYS_SOCKET_H
#define LWS_SHIM_SYS_SOCKET_H
#include_next <sys/socket.h>
#ifndef SOMAXCONN
#define SOMAXCONN 128
#endif
#endif
