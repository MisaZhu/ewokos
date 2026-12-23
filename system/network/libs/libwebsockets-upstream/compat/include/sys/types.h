#ifndef LWS_SHIM_SYS_TYPES_H
#define LWS_SHIM_SYS_TYPES_H
#include_next <sys/types.h>
#ifndef LWS_SHIM_U_INT_DEFINED
#define LWS_SHIM_U_INT_DEFINED
typedef unsigned int u_int;
typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned long u_long;
#endif
#endif
