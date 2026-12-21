#ifndef FS_INFO_H
#define FS_INFO_H

#include "ewokdef.h"
#include <stdint.h>
#include <ewoksys/ewokdef.h>
#ifdef __cplusplus 
extern "C" { 
#endif

/*
 * vfs_get_mount_by_id() scan sentinel: the id is past the live mount table
 * (which vfsd grows on demand, so there is no fixed slot count to loop to).
 * A free slot INSIDE the table returns -1; only this code ends a scan.
 */
#define FS_MOUNT_ITER_END (-2)
#define FS_NODE_NAME_MAX 64
#define FS_FULL_NAME_MAX 512

enum {
	FS_TYPE_UNKNOWN = 0,
	FS_TYPE_DIR,
	FS_TYPE_FILE,
	FS_TYPE_LINK,
	FS_TYPE_PIPE,
	FS_TYPE_CHAR,
	FS_TYPE_BLOCK
};

#define FS_TYPE_ANNOUNIMOUS 0x80000000
#define FS_TYPE_MASK        0x7fffffff

#define FS_BASE_TYPE(type)   ((uint32_t)(type) & FS_TYPE_MASK)
#define FS_IS_TYPE(type, expected) (FS_BASE_TYPE(type) == (uint32_t)(expected))
#define FS_IS_ANONYMOUS(type) (((uint32_t)(type) & FS_TYPE_ANNOUNIMOUS) != 0)

enum {
	FS_CMD_NONE = 0,
	FS_CMD_OPEN,
	FS_CMD_STAT,
	FS_CMD_CREATE,
	FS_CMD_CLOSE,
	FS_CMD_READ,
	FS_CMD_WRITE,
	FS_CMD_READ_BLOCK,
	FS_CMD_WRITE_BLOCK,
	FS_CMD_SEEK,
	FS_CMD_SHM,
	FS_CMD_CNTL,
	FS_CMD_DUP,
	FS_CMD_UNLINK,
	FS_CMD_CLEAR_BUFFER,
	FS_CMD_FLUSH,
	FS_CMD_INTERRUPT,
	FS_CMD_DEV_CNTL,
	FS_CMD_SET,
	FS_CMD_GET,
	FS_CMD_CMD,
	FS_CMD_KIDS,
	FS_CMD_POLL
};

enum {
	DEV_CNTL_REFRESH = 0x10000
};

#define DESC_MAX 128

typedef struct {
	int32_t pid;
	ewokos_addr_t org_node;
	char org_name[FS_FULL_NAME_MAX];
	char desc[DESC_MAX];
} mount_t;

typedef struct {
	uint16_t	mode;		/* File mode */
	uint16_t	uid;		/* Owner Uid */
	uint16_t	gid;		/* Group Id */
	off_t	    size;		/* Size in bytes */
	uint32_t	atime;	/* Access time */
	uint32_t	ctime;	/* Creation time */
	uint32_t	mtime;	/* Modification time */
	uint16_t	links_count;	/* Links count */
} node_stat_t;

#define FS_STATE_CHANGED 0x01
#define FS_STATE_BUSY_R  0x02
#define FS_STATE_BUSY_W  0x04
#define FS_STATE_BUSY_X  0x08
#define FS_STATE_KIDS_LOADED 0x10

typedef struct {
	uint32_t type;
	ewokos_addr_t node;
	int32_t  mount_pid;
	char     name[FS_NODE_NAME_MAX];

	node_stat_t stat;
	ewokos_addr_t data;
	uint32_t state;
} fsinfo_t;


#ifdef __cplusplus 
}
#endif

#endif
