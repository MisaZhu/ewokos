#ifndef DEVICE_CMD_H
#define DEVICE_CMD_H

#include <ewoksys/fsinfo.h>
#include <ewoksys/proto.h>

#ifdef __cplusplus
extern "C" {
#endif

extern int dev_set(int dev_pid, fsinfo_t* info, int update_kind);
extern int dev_stat(int dev_pid, fsinfo_t* info, node_stat_t* stat);
extern int dev_create(int dev_pid, fsinfo_t* info_to, fsinfo_t* info);
extern int dev_unlink(int dev_pid, ewokos_addr_t node, const char* fname);
extern int dev_open(int dev_pid, int fd, fsinfo_t* info, int oflag);
extern int dev_read(int dev_pid, int fd, fsinfo_t* info, off_t offset, void* buf, uint32_t size);
extern int dev_read_dma(int dev_pid, int fd, fsinfo_t* info, off_t offset, void* buf, uint32_t size);
extern int dev_write(int dev_pid, int fd, fsinfo_t* info, off_t offset, const void* buf, uint32_t size);
/* lifecycle hooks for the per-fd persistent transfer-buffer cache */
extern void dev_io_on_close(int fd);
extern void dev_io_on_fork(void);
extern int dev_poll(int dev_pid, int fd, fsinfo_t* info, uint32_t* events);
extern int dev_flush(int dev_pid, int fd, ewokos_addr_t node, int8_t wait);
extern int dev_shm(int dev_pid, int fd, ewokos_addr_t node, int* size);
extern int dev_read_block(int dev_pid, void* buf, uint32_t size, int32_t index);
extern int dev_write_block(int dev_pid, const void* buf, uint32_t size, int32_t index);
extern int dev_fcntl(int dev_pid, int fd, fsinfo_t* info, int cmd, proto_t* arg_in, proto_t* arg_out);
extern int dev_cmd_cntl(const char* fname, int cmd, proto_t* in, proto_t* out);

extern int dev_get_by_name(int dev_pid, const char* fname, fsinfo_t* info);
extern fsinfo_t* dev_kids(int dev_pid, fsinfo_t* info, uint32_t *num);


#ifdef __cplusplus
}
#endif

#endif
