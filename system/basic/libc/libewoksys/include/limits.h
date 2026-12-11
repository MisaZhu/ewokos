#ifndef EWOKOS_LIMITS_H
#define EWOKOS_LIMITS_H

/*
 * POSIX requires SSIZE_MAX in <limits.h>, but newlib's limits.h does not
 * provide it.  Chain to the toolchain header and fill in the gap
 * (ssize_t is long on all EwokOS targets, see sys/types.h).
 */
#include_next <limits.h>

#ifndef SSIZE_MAX
#define SSIZE_MAX LONG_MAX
#endif
#ifndef SSIZE_MIN
#define SSIZE_MIN LONG_MIN
#endif

#else
/*
 * libc itself builds with -I<source include> -I<SDK include>, so this
 * header exists twice on the search path; the include_next above lands
 * on the staged copy.  Keep chaining instead of stopping at the guard.
 */
#include_next <limits.h>
#endif