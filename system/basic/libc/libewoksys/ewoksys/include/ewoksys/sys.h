#ifndef SYS_H
#define SYS_H

#include <sysinfo.h>

#ifdef __cplusplus
extern "C" {
#endif

int sys_get_sys_info(sys_info_t* info);
extern vsyscall_info_t* _vsyscall_info;

/*
 * BKL (kernel_lock) hold/wait statistics, SMP only (UP returns zeros).
 * reset=1 zeroes the kernel counters after the snapshot, so a measurement
 * window is: sys_klock_stats(&s, 1); ...load...; sys_klock_stats(&s, 0).
 * Returns 0 on success, -1 on rejection (old kernels answer -1 too).
 */
int sys_klock_stats(klock_stats_t* stats, int reset);

/*
 * Runtime task ceiling (kernel.conf max_task_num, processes AND threads),
 * queried via sys_get_sys_info once and cached - these bounds sit on hot
 * libc paths. The kernel backs vsyscall proc_info[] for exactly this many
 * entries, so the value IS the table capacity. On query failure it falls
 * back to the fixed pid ABI ceiling (1024). Never use a compile-time macro
 * for the live bound: the configured value is a runtime property.
 */
uint32_t sys_get_max_task_num(void);

/*
 * Publish freshly written code at [vaddr, vaddr+size) to the instruction
 * fetch path. EL0 cannot run DC CIVAC / IC IVAU itself on EwokOS (the kernel
 * leaves SCTLR_EL1.UCI clear), so a dynamic loader or a JIT must ask the
 * kernel to clean the D-cache to PoU and broadcast an I-cache invalidate.
 * Returns 0 on success, -1 when the range is rejected or nothing is current.
 */
int sys_cache_sync(void* vaddr, unsigned int size);

/*
 * Cache maintenance on a user range, for drivers that keep a DMA buffer
 * cacheable: EL0 cannot run DC CVAC/CIVAC/IVAC itself, so a driver has no
 * other way to publish CPU-written bytes to the device or to drop lines the
 * device has overwritten. op is 0 clean, 1 invalidate, 2 clean+invalidate.
 */
#define SYS_CACHE_OP_CLEAN        0
#define SYS_CACHE_OP_INVAL        1
#define SYS_CACHE_OP_CLEAN_INVAL  2
int sys_cache_op(void* vaddr, unsigned int size, int op);

/*
 * Anonymous per-page-permission mappings drawn from the kernel's dedicated
 * user-mapping window (SYS_MMAP_ANON / SYS_MPROTECT / SYS_MUNMAP; see
 * DL_WINDOW_* in the kernel's <mm/mmu.h>). These exist so a dynamic loader can
 * give a plugin's text segment read-only-and-execute and its data segment
 * read-write (W^X); the sbrk heap cannot express per-page permissions, so
 * libc's mmap()/mprotect() prefer these and fall back to heap emulation when
 * sys_mmap_anon() reports no window.
 *
 * sys_mmap_anon returns NULL when the kernel has no window (a 32-bit target,
 * where DL_WINDOW_SIZE is 0, or a kernel older than these calls) or the window
 * is full - in both cases the caller falls back to the heap emulation, so NULL
 * is never a hard error. `size` is rounded up to EWOK_MMAP_ANON_ALIGN inside
 * both sys_mmap_anon and sys_munmap so the two always release exactly what was
 * allocated. `prot` is an EWOK_PROT_* word, equal to <sys/mman.h>'s PROT_*.
 * sys_mprotect and sys_munmap return 0 on success, -1 on a rejected range.
 */
void* sys_mmap_anon(unsigned int size, int prot);
int   sys_mprotect(void* vaddr, unsigned int size, int prot);
int   sys_munmap(void* vaddr, unsigned int size);

#ifdef __cplusplus
}
#endif

#endif
