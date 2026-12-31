#ifndef VFS_H
#define VFS_H

#include <ewoksys/fsinfo.h>
#include <ewoksys/mstr.h>
#include <ewoksys/proto.h>
#include <ewoksys/proc.h>
#include <ewoksys/vfsc.h>
#include <ewoksys/vdevice.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
	uint32_t flags;
	uint32_t fd_flags;
	off_t offset;
	uint32_t odid;
	fsinfo_t info;
} fsfile_t;

typedef struct pollfd {
    int      fd;       
    uint16_t events;   
    uint16_t revents;  
} vfs_pollfd_t;

#define VFS_BACKUP_FD0 (MAX_OPEN_FILE_PER_PROC-3)
#define VFS_BACKUP_FD1 (MAX_OPEN_FILE_PER_PROC-2)

void vfs_fullname(const char* fname, char* ret, uint32_t len);
/* Resolve an open fd to its absolute path by walking the parent chain;
 * returns 0 on success, -1 if the fd is invalid or the path overflows. */
int  vfs_fd_fullname(int fd, char* ret, uint32_t len);

int       vfs_get_flags(int fd);
int       vfs_set_flags(int fd, int flags);
int       vfs_get_fd_flags(int fd);
int       vfs_set_fd_flags(int fd, int flags);
void      vfs_init(void);
void      vfs_on_fork(void); /* reset shm pipe mappings after fork in child */
int       vfs_read_pipe(int fd, ewokos_addr_t node, void* buf, uint32_t size, bool block);
int       vfs_write_pipe(int fd, ewokos_addr_t node, const void* buf, uint32_t size, bool block);
int       vfs_open(fsinfo_t* info, int wr);
int       vfs_close_info(int fd); //close but not set device
int       vfs_close(int fd);
int       vfs_new_node(fsinfo_t* info, ewokos_addr_t node_to, bool vfs_node_only, bool vfs_write_over);
int       vfs_new_nodes(fsinfo_t* infos, uint32_t num, ewokos_addr_t node_to);
int       vfs_del_node(ewokos_addr_t node);
int       vfs_get_node_refs(ewokos_addr_t node, int* refs, int* refs_w);
int       vfs_get_by_name(const char* fname, fsinfo_t* info);
int       vfs_get_by_node(ewokos_addr_t node, fsinfo_t* info);
int       vfs_get_parent_by_node(ewokos_addr_t node, fsinfo_t* info);
int       vfs_get_by_fd(int fd, fsinfo_t* info);
int       vfs_set_by_fd(int fd, fsinfo_t* info);

int       vfs_clear_poll_events(ewokos_addr_t node_id, uint32_t events);
uint32_t  vfs_get_poll_events(int fd);
int       vfs_block_by_fd(int fd, int event);
int       vfs_block_by_fd_timeout(int fd, int event, uint32_t timeout_usec);

off_t   vfs_tell(int fd);
int       vfs_seek(int fd, off_t offset);

int       vfs_update(fsinfo_t* info, bool do_dev);
int       vfs_sync(fsinfo_t* info, bool do_dev);
/*
 * Scan the mount table by slot id: 0 = entry copied out, -1 = free slot
 * (skip), FS_MOUNT_ITER_END = past the table (stop). The table grows on
 * demand inside vfsd, so there is no fixed count to loop to.
 */
int       vfs_get_mount_by_id(int id, mount_t* mount);
int       vfs_get_mount_by_fname(const char* fname, mount_t* mount, char* dev_fname, int dev_fname_sz);

fsinfo_t* vfs_kids(fsinfo_t* info, uint32_t* num);

int       vfs_mount(ewokos_addr_t mount_node_to, ewokos_addr_t node, const char* dev_desc);
int       vfs_umount(ewokos_addr_t node);

int       vfs_create(const char* fname, fsinfo_t* ret, int type, int mode, bool vfs_node_only, bool autodir);
int       vfs_create_open(const char* fname, fsinfo_t* ret, int type, int mode, bool vfs_node_only, bool autodir);
int       vfs_create_uid(const char* fname, fsinfo_t* ret, int type, int mode, bool vfs_node_only, bool autodir, int uid, int gid);
uint8_t*  vfs_readfile(const char* fname, int* sz);
int       vfs_readfile_to_buf(const char* fname, uint8_t* buf, int buf_size);
const char* vfs_dir_name(const char* fname, char* ret, uint32_t len);
const char* vfs_file_name(const char* fname, char* ret, uint32_t len);
const char* vfs_full_file_name(const char* fname, const char* ref_fname, char* ret, uint32_t len);
int       vfs_dup(int fd);
int       vfs_dup2(int fd, int to);
int       vfs_open_pipe(int fd[2]);
int       vfs_pipe_attach(int shm_id, int* wfd);
int       vfs_flush(int fd, bool wait);
int32_t   vfs_shm(int fd, int* size); 

int       vfs_read(int fd, fsinfo_t* info, void* buf, uint32_t size);
int       vfs_pread(int fd, fsinfo_t* info, void* buf, uint32_t size, off_t offset);
int       vfs_pread_dma(int fd, fsinfo_t* info, void* buf, uint32_t size, off_t offset);
int       vfs_write(int fd, fsinfo_t* info, const void* buf, uint32_t size);

int       vfs_fcntl(int fd, int cmd, proto_t* in, proto_t* out);
int       vfs_fcntl_wait(int fd, int cmd, proto_t* in);

int       vfs_block(ewokos_addr_t node, int event);
/* one-shot wait-queue registration (no sleep): drivers that run their own
   proc_block_by() loop use this; register fastpath with legacy fallback */
int       vfs_block_raw(ewokos_addr_t node, int event);
int       vfs_block_by_node_timeout(ewokos_addr_t node, int event, uint32_t timeout_usec);
int       vfs_unblock(ewokos_addr_t node);
int       vfs_wakeup(ewokos_addr_t node, int event);
int       vfs_poll(vfs_pollfd_t* fds, int num, int timeout);

#ifdef __cplusplus
}
#endif

#endif
