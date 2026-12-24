#ifndef VDEVICE_H
#define VDEVICE_H

#include <ewoksys/fsinfo.h>
#include <ewoksys/proto.h>

#ifdef __cplusplus
extern "C" {
#endif

#define VFS_ERR_RETRY (-128)

#define MAX_TRUST_PID 10

/*
 * Framework-level FS_CMD_DEV_CNTL sub-commands. Deliberately placed in the
 * high (0x8000_0000+) range so the whole low command space stays free for
 * driver/vendor-defined dev_cntl commands. DEV_CMD_UMOUNT asks a mounted
 * daemon to finalize and release its mount and then stop: a driver with a
 * dev_cntl handler owns the flow, otherwise the vdevice framework performs
 * the default detach (dev->umount hook when present, else a direct umount).
 */
#define DEV_CMD_UMOUNT ((int)0x80000001)
/* Reattach an already-running device daemon at a new namespace path. */
#define DEV_CMD_REMOUNT ((int)0x80000002)

typedef struct st_vdevice {
	bool terminated;
    bool loop_step_threaded;
	char desc[DESC_MAX];
	fsinfo_t mnt_info;
	/* Node this daemon was mounted on before the last successful remount.
	 * Readers that opened the device earlier are parked on that old node;
	 * vdevice_wakeup() signals both so they are not stranded. */
	ewokos_addr_t prev_mnt_node;
	void* extra_data;
	int (*dev_cntl)(struct st_vdevice* dev, int from_pid, int cmd, proto_t* in, proto_t* ret, void* p);
	int (*open)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, int oflag, void* p);
	int (*dup)(struct st_vdevice* dev, int from_fd, int from_pid, int dup_fd, int dup_pid, ewokos_addr_t node, fsinfo_t* fsinfo, void* p);
	int (*stat)(struct st_vdevice* dev, int from_pid, fsinfo_t* info, node_stat_t* stat, void* p);
	int (*create)(struct st_vdevice* dev, int from_pid, fsinfo_t *info_to, fsinfo_t* info, void* p);
	int (*close)(struct st_vdevice* dev, int fd, int from_pid, ewokos_addr_t node, fsinfo_t* fsinfo, void* p);
	int (*read)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, void* buf, int size, off_t offset, void* p);
	/* optional zero-copy read: buf_phys is the DMA-reachable physical address
	 * of buf, 0 when unavailable. */
	int (*read_phys)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, void* buf, uint64_t buf_phys, int size, off_t offset, void* p);
	int (*write)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, const void* buf, int size, off_t offset, void* p);
	/* optional zero-copy write: buf_phys is the DMA-reachable physical address
	 * of the caller's source buffer; this process never dereferences buf. */
	int (*write_phys)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, const void* buf, uint64_t buf_phys, int size, off_t offset, void* p);
	int (*read_block)(struct st_vdevice* dev, int from_pid, void* buf, int size, int index, void* p);
	int (*write_block)(struct st_vdevice* dev, int from_pid, const void* buf, int size, int index, void* p);
	int32_t (*shm)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* fsinfo, int* size, void* p);
	int (*flush)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* fsinfo, void* p);
	int (*fcntl)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, int cmd, proto_t* in, proto_t* out, void* p);
	int (*set)(struct st_vdevice* dev, int from_pid, fsinfo_t* info, void* p);
	int (*get)(struct st_vdevice* dev, int from_pid, const char* fname, fsinfo_t* info, void* p);
	/* list a directory: returns a malloc'd fsinfo_t array (freed by the
	 * dispatcher) with *num entries. NULL means the listing FAILED; an
	 * empty directory must return a non-NULL buffer with *num == 0. */
	fsinfo_t* (*kids)(struct st_vdevice* dev, fsinfo_t* info_dir, uint32_t* num, void* p);
	char* (*cmd)(struct st_vdevice* dev, int from_pid, int argc, char**argv, void* p);
	int (*mount)(struct st_vdevice* dev, fsinfo_t* mnt_point, void* p);
	int (*mounted)(struct st_vdevice* dev, ewokos_addr_t node, void* p);
	int (*umount)(struct st_vdevice* dev, ewokos_addr_t node, void* p);
	int (*unlink)(struct st_vdevice* dev, fsinfo_t* info, const char* fname, void* p);
	int (*clear_buffer)(struct st_vdevice* dev, ewokos_addr_t node, void* p);
	void (*interrupt)(struct st_vdevice* dev, proto_t* in, void* p);
	void (*handled)(struct st_vdevice* dev, void* p);
	int (*loop_step)(struct st_vdevice* dev, void* p);
	uint32_t (*check_poll_events)(struct st_vdevice* dev, int fd, int from_pid, fsinfo_t* info, void* p);
} vdevice_t;

/* Call before device_run only for concurrent drivers. */
/* Static table of bounded, no-input device queries. */
extern void device_route_queries(const int* commands, unsigned count);
extern void device_route_serial(void);
/* Opt in before device_run only if the packet worker may migrate. */
extern void device_route_adaptive(void);
extern void device_route_lock(void);
extern void device_route_unlock(void);
extern void device_enable_router(uint32_t features);
extern int device_run(vdevice_t* dev, const char* mnt_point, int mnt_type, int mode, bool multi_task);
extern void device_stop(vdevice_t* dev);
/* Wake readers/waiters on the current mount node and, after a remount, on
 * the previous node too (descriptors opened before the remount park there). */
extern void vdevice_wakeup(vdevice_t* dev, int event);

extern int dev_get_pid(const char* fname);

extern char* dev_cmd_by_pid(int pid, const char* cmd);
extern char* dev_cmd(const char* fname, const char* cmd);

extern int dev_cntl(const char* fname, int cmd, proto_t* in, proto_t* out);
extern int dev_cntl_by_pid(int pid, int cmd, proto_t* in, proto_t* out);

extern fsinfo_t*  dev_get_file(int fd, int pid, ewokos_addr_t node);
extern int dev_update_file(int fd, int from_pid, fsinfo_t* finfo);
extern int vdevice_count_node_refs(ewokos_addr_t node);

#ifdef __cplusplus
}
#endif

#endif
