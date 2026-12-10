#ifndef DIRENT_H
#define DIRENT_H

#include <ewoksys/fsinfo.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif


#define	DT_DIR     FS_TYPE_DIR
#define DT_BLK     FS_TYPE_BLOCK
#define DT_CHR     FS_TYPE_CHAR
#define DT_FIFO    FS_TYPE_PIPE
#define DT_LNK     FS_TYPE_LINK
#define DT_REG     FS_TYPE_FILE
//#define DT_SOCK  FS_TYPE_SOCKET
#define DT_UNKNOWN FS_TYPE_UNKNOWN

struct dirent {
	ino_t     d_ino;       /* Inode number */
	off_t     d_off;       /* Not an offset; see below */
	uint16_t  d_reclen;    /* Length of this record */
	uint8_t   d_type;      /* Type of file; not supported by all filesystem types */
	char      d_name[FS_NODE_NAME_MAX]; /* Null-terminated filename */
};

typedef struct {
	uint32_t      num;    //kids num
	fsinfo_t*     kids;   //kids info
	uint32_t      offset; //read offset
	struct dirent entry;  //per-directory cached entry for readdir
	char          name[FS_NODE_NAME_MAX]; //directory path (for dirfd)
	int           fd;     //lazily opened fd for dirfd(), -1 if none
} DIR;

DIR*           opendir(const char* name);
/* Takes ownership of fd: closedir() closes it. */
DIR*           fdopendir(int fd);
int            closedir(DIR* dirp);
int            dirfd(DIR* dirp);
long           telldir(DIR* dirp);
struct dirent* readdir(DIR *dirp);
void           rewinddir(DIR* dirp);
void           seekdir(DIR* dirp, long loc);

#ifdef __cplusplus
}
#endif

#endif
