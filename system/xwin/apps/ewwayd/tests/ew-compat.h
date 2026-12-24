#include <time.h>
#include <stdio.h>
#include <errno.h>
#ifndef EPROTO
#define EPROTO 71
#endif
#ifndef PF_LOCAL
#define PF_LOCAL AF_UNIX
#endif
/* Only used by optional WAYLAND_DEBUG tracing in connection.c. */
static inline FILE *open_memstream(char **ptr,size_t *size) {
    errno=ENOTSUP;
    return NULL;
}
