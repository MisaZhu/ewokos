#ifndef ERROR_NO_H
#define ERROR_NO_H

#ifdef __cplusplus
extern "C" {
#endif

int *__errno(void);

#ifdef __cplusplus
}
#endif

#ifndef errno
#define errno (*__errno())
#endif

#undef	ENONE
#undef	EAGAIN
#undef	ENOTEMPTY
#undef	ENOENT
#undef	EPERM
#undef	EEXIST
#undef	ERANGE
#undef	ETIMEDOUT
#undef	EINVAL
#undef	ENOMEM
#undef	EBUSY
#undef  EAFNOSUPPORT

/*
 * POSIX requires the E* names to be macros usable with #ifdef (CPython's
 * errnomodule probes them that way), so they are #defines rather than an
 * enum.  Values are the historical EwokOS numbering, unchanged.
 * ENOTSUP is intentionally left to the EOPNOTSUPP alias further down.
 */
#define ENONE        0
#define EAGAIN       1
#define ENOTEMPTY    2
#define ENOENT       3
#define EPERM        4
#define ERANGE       5
#define ETIMEDOUT    6
#define EEXIST       7
#define EINVAL       8
#define ENOMEM       9
#define EBUSY        10
#define EIO          11
#define EBADF        12
#define EINTR        13
#define EPIPE        14
#define E2BIG        15
#define EACCES       16
#define ECHILD       17
#define EDEADLK      18
#define EFAULT       19
#define EMFILE       20
#define EMLINK       21
#define ENAMETOOLONG 22
#define ENFILE       23
#define ENODEV       24
#define ENOEXEC      25
#define ENOLCK       26
#define ENOSYS       27
#define ENOSPC       28
#define ENOTTY       29
#define EISDIR       30
#define ENOTDIR      31
#define ENXIO        32
#define ESRCH        33
#define EILSEQ       34
/* 35 was ENOTSUP in the old enum; keep the hole so values stay put. */
#define EFBIG        36
#define EROFS        37
#define ESPIPE       38
#define EXDEV        39
#define EDOM         40

#ifndef EAFNOSUPPORT
#define EAFNOSUPPORT 97
#endif

/* common aliases and socket-related codes (Linux-compatible values) */
#ifndef EWOULDBLOCK
#define EWOULDBLOCK EAGAIN
#endif
#ifndef EDEADLOCK
#define EDEADLOCK EDEADLK
#endif
#ifndef ENOMSG
#define ENOMSG 42
#endif
#ifndef EMSGSIZE
#define EMSGSIZE 90
#endif
#ifndef ENOTSOCK
#define ENOTSOCK 88
#endif
#ifndef EDESTADDRREQ
#define EDESTADDRREQ 89
#endif
#ifndef EPROTOTYPE
#define EPROTOTYPE 91
#endif
#ifndef ENOPROTOOPT
#define ENOPROTOOPT 92
#endif
#ifndef EPROTONOSUPPORT
#define EPROTONOSUPPORT 93
#endif
#ifndef ESOCKTNOSUPPORT
#define ESOCKTNOSUPPORT 94
#endif
#ifndef EOPNOTSUPP
#define EOPNOTSUPP 95
#endif
#ifndef ENOTSUP
#define ENOTSUP EOPNOTSUPP
#endif
#ifndef EPFNOSUPPORT
#define EPFNOSUPPORT 96
#endif
#ifndef EADDRINUSE
#define EADDRINUSE 98
#endif
#ifndef EADDRNOTAVAIL
#define EADDRNOTAVAIL 99
#endif
#ifndef ENETDOWN
#define ENETDOWN 100
#endif
#ifndef ENETUNREACH
#define ENETUNREACH 101
#endif
#ifndef ENETRESET
#define ENETRESET 102
#endif
#ifndef ECONNABORTED
#define ECONNABORTED 103
#endif
#ifndef ECONNRESET
#define ECONNRESET 104
#endif
#ifndef ENOBUFS
#define ENOBUFS 105
#endif
#ifndef EISCONN
#define EISCONN 106
#endif
#ifndef ENOTCONN
#define ENOTCONN 107
#endif
#ifndef ESHUTDOWN
#define ESHUTDOWN 108
#endif
#ifndef ETOOMANYREFS
#define ETOOMANYREFS 109
#endif
#ifndef ECONNREFUSED
#define ECONNREFUSED 111
#endif
#ifndef EHOSTDOWN
#define EHOSTDOWN 112
#endif
#ifndef EHOSTUNREACH
#define EHOSTUNREACH 113
#endif
#ifndef EALREADY
#define EALREADY 114
#endif
#ifndef EINPROGRESS
#define EINPROGRESS 115
#endif
#ifndef ESTALE
#define ESTALE 116
#endif
#ifndef ENODATA
#define ENODATA 61
#endif
#ifndef EOVERFLOW
#define EOVERFLOW 75
#endif
#ifndef ECANCELED
#define ECANCELED 125
#endif
/* local value: Linux uses 40 but that slot is EDOM in EwokOS numbering */
#ifndef ELOOP
#define ELOOP 41
#endif

#endif
