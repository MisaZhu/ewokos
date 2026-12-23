#ifndef __EWOKSYS_MTP_H__
#define __EWOKSYS_MTP_H__
#include <stdint.h>

/* Device-node dev_cntl commands served by usbhostd for its MTP interface. */
#define MTP_CMD_INFO    50 /* out: mtp_info_t */
#define MTP_CMD_HANDLES 51 /* in: storage, parent; out: u32 count + u32 handles */
#define MTP_CMD_OBJINFO 52 /* in: handle; out: mtp_objinfo_t */
#define MTP_CMD_READ    54 /* in: handle, offset, length; out: bytes */
#define MTP_CMD_DELETE  56 /* in: handle */
#define MTP_CMD_SEND_BEGIN 57 /* in: parent, size, name; out: handle */
#define MTP_CMD_SEND_DATA  58 /* in: bytes; out: written */
#define MTP_CMD_SEND_END   59 /* out: handle */

#define MTP_MAX_NAME 256
#define MTP_MAX_HANDLES 256

typedef struct {
    uint32_t present;
    uint32_t storage_id;
    uint64_t max_capacity;
    uint64_t free_space;
    char description[128];
} mtp_info_t;

typedef struct {
    uint32_t handle;
    uint32_t parent;
    uint32_t format;
    uint32_t reserved;
    uint64_t size;
    char name[MTP_MAX_NAME];
} mtp_objinfo_t;

#endif
