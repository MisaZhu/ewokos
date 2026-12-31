#ifndef PROC_H
#define PROC_H

#include <ewoksys/ewokdef.h>
#include <ewoksys/exec_img.h>
#include <procinfo.h>

#ifdef __cplusplus
extern "C" {
#endif

#define MAX_OPEN_FILE_PER_PROC 128

int      get_vfsd_pid(void);
int      get_cored_pid(void);

void     proc_exec_elf(const char* cmd_line, int32_t shm_id, int32_t size);
int      proc_exec_img(const char* cmd_line, int32_t shm_id, const exec_img_t* img);
int      proc_getpid(int pid);
int      proc_getpid_or_raw(int pid);
int      proc_info(int pid, procinfo_t* info);
void     proc_detach(void);

void     proc_block(void);
void     proc_block_by(ewokos_addr_t token);
void     proc_block_timeout(ewokos_addr_t token, uint32_t timeout_usec);
void     proc_wakeup(int32_t pid);
void     proc_wakeup_by(int32_t pid, ewokos_addr_t token);
void     proc_init(void);
int      proc_fork(void);
void     proc_exit(void);
uint32_t proc_check_uuid(int32_t pid, uint32_t uuid);
uint32_t proc_get_uuid(int32_t pid);

void*    proc_malloc_expand(int64_t size);
void     proc_malloc_free(void);
uint32_t proc_malloc_size(void);
/* Return fully-free interior heap pages to the kernel without moving the
 * break (SYS_MALLOC_RELEASE). Pages refault zeroed on reuse. Returns pages
 * released, or -1 on an invalid range / a kernel without the call. */
int32_t  proc_malloc_release(void* addr, ewokos_addr_t size);

int      proc_nsleep_precise(uint64_t nsec);

int      proc_exec(const char* cmd_line);
int      proc_exec_with_cmdline(const char* path, const char* cmd_line);
void     proc_priority(uint32_t pid, uint32_t priority);
/* Format a byte count without truncating 64-bit AArch64 memory sizes. */
const char* get_mem_size_desc(ewokos_addr_t size, char ret[]);

extern int _vfsd_pid;
extern int _cored_pid;
extern int _current_pid;
extern bool _proc_global_need_lock;
/* Compatibility no-op; the heap mutex is statically initialized. */
void proc_malloc_lock_prepare(void);

#ifdef __cplusplus
}
#endif

#endif
