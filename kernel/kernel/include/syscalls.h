#ifndef SYSCALLS_H
#define SYSCALLS_H


#define IPC_ERROR_RETRY      -1
#define IPC_ERROR_SELF       -2
#define IPC_ERROR_NO_READY   -3
#define IPC_ERROR_IN_INTR    -3

#define DMA_MAGIC   0xCAFECAFF

/* SYS_SEMAPHORE_ALLOC: arg0=0 allocates a private semaphore (legacy ABI).
 * Nonzero keys retrieve kernel-owned hardware locks. Successful lookups
 * return SYS_SEM_HANDLE_TAG | id; old kernels return an untagged private id,
 * which callers must free and reject rather than running without a lock. */
#define SYS_SEM_VC_MAILBOX 1u
#define SYS_SEM_COUNT      1u
#define SYS_SEM_HANDLE_TAG 0x40000000u

/*
 * ABI of the anonymous user-mapping window (SYS_MMAP_ANON / SYS_MPROTECT /
 * SYS_MUNMAP below, DL_WINDOW_* in <mm/mmu.h> on the kernel side).
 *
 * EWOK_MMAP_ANON_ALIGN is both the allocation granularity and the alignment
 * the kernel guarantees for an address it returns. libc rounds a requested
 * length UP to it before calling and records that rounded length, so the
 * matching SYS_MUNMAP always releases whole slots; a caller that unmapped a
 * partial slot would leave the rest of it unallocatable.
 *
 * EWOK_PROT_* must stay equal to <sys/mman.h>'s PROT_*, which lets libc hand
 * a prot word straight through untranslated. libgloss checks the equality at
 * build time; if newlib ever renumbers them, that check fails the build
 * instead of silently granting the wrong permission.
 */
#define EWOK_MMAP_ANON_ALIGN (64*1024)
#define EWOK_PROT_NONE  0x0
#define EWOK_PROT_READ  0x1
#define EWOK_PROT_WRITE 0x2
#define EWOK_PROT_EXEC  0x4

enum {
	SYS_NONE = 0,
	SYS_KPRINT, 
	//proccess memory manage
	SYS_MALLOC_EXPAND,
	SYS_MALLOC_SIZE,
	SYS_FREE,

	/* exec: (cmd, shm_id, const exec_img_t*). The kernel is ELF-free;
	   user space parses the executable into an image descriptor. */
	SYS_EXEC_IMG,
	SYS_FORK,
	SYS_THREAD,
	SYS_YIELD,
	SYS_WAIT_PID,
	/* Not a syscall: SYS_WAIT_PID's "child still alive, caller was parked
	   and woken by some edge" return value. libc re-issues SYS_WAIT_PID
	   (level-triggered re-check); only a reaped zombie returns its exit
	   code, a vanished child returns -1. */
	SYS_WAIT_PID_AGAIN,
	SYS_USLEEP,
	SYS_EXIT,
	SYS_DETACH,
	SYS_BLOCK,
	SYS_WAKEUP,
	SYS_SIGNAL_SETUP,
	SYS_SIGNAL,
	SYS_SIGNAL_END,

	SYS_GET_PID,
	SYS_GET_THREAD_ID,

	SYS_IPC_PING,
	SYS_IPC_READY,

	SYS_PROC_GET_CMD,
	SYS_PROC_GET_UID,
	SYS_PROC_SET_UID,

	//share memory syscalls
	SYS_PROC_SHM_GET,
	SYS_PROC_SHM_MAP,
	SYS_PROC_SHM_UNMAP,

	SYS_GET_SYS_INFO,
	SYS_GET_SYS_STATE,
	SYS_GET_VSYSCALL_INFO,
	SYS_GET_PROC,
	SYS_GET_PROCS_NUM,
	SYS_GET_PROCS,

	SYS_MEM_MAP,
	SYS_MEM_MAP_NOCACHE,
	SYS_V2P,
	SYS_P2V,

	//internal proccess communication
	SYS_IPC_SETUP,
	SYS_IPC_CALL,
	SYS_IPC_GET_ARG,
	SYS_IPC_SET_RETURN,
	SYS_IPC_GET_RETURN,
	SYS_IPC_END,
	SYS_IPC_DISABLE,
	SYS_IPC_ENABLE,

	SYS_CORE_READY,
	SYS_CORE_PID,
	SYS_GET_KEVENT,

	SYS_INTR_SETUP,
	SYS_INTR_END,

	SYS_SEMAPHORE_ALLOC,
	SYS_SEMAPHORE_FREE,
	SYS_SEMAPHORE_ENTER,
	SYS_SEMAPHORE_TRY_ENTER,
	SYS_SEMAPHORE_QUIT,
	SYS_SOFT_INT,

	SYS_PROC_GET_GID,
	SYS_PROC_SET_GID,

	SYS_DMA_ALLOC,
	SYS_DMA_FREE,
	SYS_DMA_PHY_ADDR,
	/* Reserved slot (former SYS_DMA_SET, removed: static DMA carve-out
	   registration had no users; block 0 (the dynamic sys_dma range) is
	   the only block). Kept so later syscall numbers do not shift. */
	SYS_RESERVED2,

	SYS_MMIO_RW,
	SYS_PROC_PRIORITY,

	SYS_SHM_PHY_ADDR,
	SYS_PROC_SHM_CTRL,
	SYS_BLOCK_TIMEOUT,
	SYS_SEMAPHORE_ENTER_TIMEOUT,
	SYS_SEMAPHORE_ALLOC_COUNT,
	SYS_SEMAPHORE_GET_COUNT,
	/* Reserved slot (former SYS_DMA_UNMAP, removed: sys_mem_map no longer
	   tracks dma peer mappings; peers drop them with SYS_MEM_UNMAP). Kept
	   so later syscall numbers do not shift; reusable by a future call. */
	SYS_RESERVED1,

	//capability management (see cap.h)
	SYS_CAP_MINT,
	SYS_CAP_REVOKE,
	SYS_CAP_GRANT,
	SYS_CAP_GET,
	/* install one entry into the kernel's exec-time capability policy
	   (CAP_ROOT only); matching rules are granted automatically on exec */
	SYS_CAP_POLICY_ADD,

	/* Publish user-written bytes to the instruction-fetch path:
	   arg0 = user vaddr, arg1 = size. Cleans the D-cache to PoU over the
	   range and broadcasts an I-cache invalidate. Needed because EL0 cannot
	   run DC CIVAC / IC IVAU itself (SCTLR_EL1.UCI is left clear), so a
	   dynamic loader or a JIT has no other way to make new code executable. */
	SYS_CACHE_SYNC,

	/* Anonymous user mappings drawn from the per-process window described by
	   DL_WINDOW_* in <mm/mmu.h> instead of from the sbrk heap. A dynamic
	   loader needs per-page permissions to give a plugin's text segment RO+X
	   and its data segment RW; the heap cannot express that (every heap page
	   is RW+X and mprotect() over it was a no-op), so plugin code used to sit
	   in the same pages as malloc's free lists.

	   SYS_MMAP_ANON(size, prot) returns a window address, or 0 when the
	   window is absent or exhausted - libc reads 0 as "fall back to the heap
	   emulation", so mmap() keeps working on targets without a window.
	   SYS_MPROTECT(vaddr, size, prot) and SYS_MUNMAP(vaddr, size) only act
	   inside the window and reject anything else. */
	SYS_MMAP_ANON,
	SYS_MPROTECT,
	SYS_MUNMAP,

	/* Reused reserved slot (former SYS_DMA_SYNC, removed: DMA memory is
	   always Non-Cacheable, so user cache maintenance has no meaning).
	   The number stays put so later syscall numbers and the svc_counter
	   ABI do not shift for existing rootfs binaries.
	
	   SYS_IDLE_WFI: one clock-gated WFI for the per-core idle proc, then
	   return. The idle loop used to be an EL0 while(1) hot spin, burning
	   full frequency between every IRQ; this lets it wait in the kernel
	   instead. Served on the query fastpath so no kernel lock is held
	   across the WFI. Only the core idle proc may call it; anyone else
	   gets -1. Old kernels answer -1 too, so a new init falls back to a
	   slow usleep loop rather than spinning. */
	SYS_IDLE_WFI,

	/* Fixed-number syscalls beyond the counted range: values sit above
	 * SYS_CALL_NUM so sys_state_t's svc_counter[SYS_CALL_NUM] ABI is
	 * preserved for existing rootfs binaries. */

	/* Architecture-specific, privileged controls. */
	SYS_PLATFORM_CTL,
	/* Drop a caller-owned SYS_MEM_MAP_NOCACHE window: arg0=VA, arg1=byte size. */
	SYS_MEM_UNMAP,
	/* madvise(DONTNEED)-style release of fully-free interior heap pages:
	 * arg0=VA, arg1=byte size. Unmaps whole pages inside [malloc_base,
	 * heap_size) WITHOUT moving the break; the demand-fault path
	 * (copy_on_write in irq.c) refaults them as zero pages on reuse.
	 * Returns pages released, or -1. */
	SYS_MALLOC_RELEASE,

	/* Allocate a physically-contiguous run from general RAM (thin wrapper
	 * over mm_alloc_contig: kalloc_contig + page_move compaction).
	 * arg0 = byte size, arg1 = physical range base, arg2 = physical range
	 * size (0 = no upper limit). Returns the page-aligned physical base of
	 * the run, or 0 on failure / lack of CAP_DMA. The run is claimed from
	 * the page allocator (busy, refs==0) so compaction will not evacuate it;
	 * its direct-map alias is non-cacheable until release, preventing stale
	 * cached writes from racing device access. Release it with
	 * SYS_FREE_PHY_CONTIG. */
	SYS_ALLOC_PHY_CONTIG,

	/* Release a run claimed by SYS_ALLOC_PHY_CONTIG: arg0 = the physical
	 * base it returned. The page allocator records no run length, so the
	 * kernel keeps a base->size registry (mirrors the DMA node list) to
	 * recover the extent, and revokes the caller's user mappings of the run
	 * before recycling its pages. Returns 0 on success, -1 if the base is
	 * unknown, the caller lacks CAP_DMA, or a block mapping covers the run.
	 * Runs left unfreed at process exit are reclaimed by proc_funeral. */
	SYS_FREE_PHY_CONTIG,

	/* Cache maintenance on a user range. EL0 cannot run DC CVAC/CIVAC/IVAC
	 * on EwokOS, so this is the only way to publish CPU-written bytes or drop
	 * stale lines for memory the kernel does NOT guarantee coherent (ordinary
	 * heap, MMIO-adjacent buffers). DMA allocations are coherent by contract
	 * and must not be maintained here. arg0 = user vaddr, arg1 = size,
	 * arg2 = 0 clean / 1 invalidate / 2 clean+invalidate. Returns 0 or -1. */
	SYS_CACHE_OP,

	/* Like SYS_DMA_ALLOC, but the returned buffer is mapped Write-Back so
	 * the CPU can read device-written data at cached speed.  DMA memory is
	 * coherent by contract: the kernel maps it Inner-Shareable Normal (see
	 * set_pte_flags), so a coherent master's accesses snoop the CPU caches
	 * and neither side needs cache maintenance.  Drivers must NOT invalidate
	 * or clean DMA ranges - it is redundant work on the hot path. */
	SYS_DMA_ALLOC_CACHED,

	/* Bind the calling task/thread to a specific logical core or HMP
	 * domain (SpacemiT K3 X100 <-> A100 switching):
	 *   arg0 >= 0 : explicit logical core ID in [0, cores).
	 *   arg0 == -1: least-loaded AI core (bit set in core_ai_mask).
	 *   arg0 == -2: least-loaded regular (non-AI) core.
	 * Cross-domain migration discards stale RVV register state so the
	 * target core never restores mismatched VLEN registers.
	 * Returns the bound logical core ID, or -1 on error. */
	SYS_BIND_CORE,

	/* Map a caller-chosen physical range Write-Combining instead of
	 * uncached: arg0 = VA, arg1 = physical base, arg2 = byte size. Same
	 * contract as SYS_MEM_MAP_NOCACHE (returns the VA, 0 only on failure;
	 * CAP_FRAME/CAP_W or CAP_ROOT), but the pages use the architecture's
	 * framebuffer attribute - PTE_ATTR_WRCOMB on x86, which lets the CPU
	 * merge consecutive stores into burst writes.
	 *
	 * A linear framebuffer is the intended caller: mapped uncached, a
	 * 3840x2160x32 scan-out costs one uncached store per pixel, and a
	 * full-frame repaint degrades to a slideshow. MMIO register windows must
	 * stay on SYS_MEM_MAP_NOCACHE - write-combining there reorders and
	 * coalesces register writes. Tear down with SYS_MEM_UNMAP as usual. */
	SYS_MEM_MAP_WC,

	/* BKL observability (SMP): arg0 = user klock_stats_t*, arg1 = sizeof
	 * the struct, arg2 = 1 to zero the counters after the snapshot. Served
	 * on the kernel_lock slow path (it writes user memory); the snapshot is
	 * taken under the lock, so it is consistent without atomics. UP kernels
	 * return an all-zero struct. Returns 0 or -1. */
	SYS_KLOCK_STATS,

	/* Attach a shm segment via a CAP_SHM slot in the caller's cnode:
	   arg0 = cap slot. Returns the segment VA or 0 (see cap.h CAP_SHM). */
	SYS_PROC_SHM_MAP_CAP,
	SYS_CALL_NUM,
	/* Kernel trace ring.  Deliberately numbered above SYS_CALL_NUM so
	 * adding it does not change sys_state_t.svc_counter[SYS_CALL_NUM] for
	 * existing rootfs binaries.  SYS_TRACE(op, arg1, arg2); see
	 * <trace_abi.h> for the TRACE_OP_* operations and request structs. */
	SYS_TRACE
};

#endif
