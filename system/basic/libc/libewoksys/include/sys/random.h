#ifndef EWOKOS_SYS_RANDOM_H
#define EWOKOS_SYS_RANDOM_H

/*
 * getrandom()/getentropy() - userspace entropy for ported code (CPython's
 * bootstrap hash, wolfSSL-style seeding).  EwokOS has no kernel entropy pool
 * and no /dev/urandom; the implementation in libgloss/compat.c mixes the
 * free-running kernel counter, wall time, pid and stack addresses through
 * splitmix64, the same source wolfSSL's ewokos port uses.  Good enough for
 * hash seeds and session ids; NOT a cryptographic RNG.
 */

#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

#define GRND_NONBLOCK 0x0001
#define GRND_RANDOM   0x0002

/* flags are accepted and ignored: there is no blocking pool to wait on.
 * Returns the number of bytes filled (always buflen) or -1 on error. */
ssize_t getrandom(void *buf, size_t buflen, unsigned int flags);

/* Fills buf with buflen bytes; fails with EIO when buflen > 256 (the
 * getentropy contract).  Returns 0 on success, -1 on error. */
int getentropy(void *buf, size_t buflen);

#ifdef __cplusplus
}
#endif

#endif