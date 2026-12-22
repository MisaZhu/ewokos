#ifndef EWOKSYS_ACTIVITY_H
#define EWOKSYS_ACTIVITY_H

#include <stdint.h>

/* Read-only dev_cntl on sdfsd and netd. One proto item, an array of
 * activity_io_t. Copy out before dereferencing (proto items may be
 * unaligned). First entry is the service lifetime total, pid = -1.
 * Remaining entries cover active owners. Match both pid and uuid. */
#define ACTIVITY_CMD_IO 0x4143494f

typedef struct {
    int32_t pid;
    uint32_t uuid;
    uint64_t bytesIn;
    uint64_t bytesOut;
} activity_io_t;

#endif
