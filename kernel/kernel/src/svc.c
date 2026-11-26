#include <kernel/kernel.h>
#include <kernel/interrupt.h>
#include <kernel/svc.h>
#include <kernel/schedule.h>
#include <kernel/system.h>
#include <kernel/proc.h>
#include <kernel/ipc.h>
#include <kernel/hw_info.h>
#include <kernel/semaphore.h>
#include <kernel/kevqueue.h>
#include <kernel/signal.h>
#include <kernel/core.h>
#include <kernel/cap.h>
#include <mm/kalloc.h>
#include <mm/shm.h>
#include <mm/dma.h>
#include <mm/kmalloc.h>
#include <sysinfo.h>
#include <dev/timer.h>
#include <syscalls.h>
#include <kstring.h>
#include <signals.h>
#include <kprintf.h>
#include <stddef.h>

#ifndef PTE_ATTR_FRAMEBUFFER
#define PTE_ATTR_FRAMEBUFFER PTE_ATTR_DEV
#endif

static uint32_t _svc_counter[SYS_CALL_NUM];
static uint32_t _svc_total;

__attribute__((weak)) ewokos_addr_t platform_control_arch(ewokos_addr_t op,
        ewokos_addr_t arg, ewokos_addr_t size) {
    (void)op; (void)arg; (void)size;
    return (ewokos_addr_t)-1;
}
#ifdef KERNEL_SMP
static int32_t _svc_stat_spin = 0;
#endif

static inline void svc_stat_lock(void) {
#ifdef KERNEL_SMP
    mcore_lock(&_svc_stat_spin);
#endif
}

static inline void svc_stat_unlock(void) {
#ifdef KERNEL_SMP
    mcore_unlock(&_svc_stat_spin);
#endif
}

static inline void svc_account(int32_t code) {
    if(code < 0 || code >= SYS_CALL_NUM)
        return;
    svc_stat_lock();
    _svc_total++;
    _svc_counter[code]++;
    svc_stat_unlock();
}

/*
 * Lock-free fastpath: ONLY calls that return scalars and never write user
 * memory may run here. A kernel write into a user buffer can take a
 * demand-paging data abort (SYS_MALLOC_RELEASE may have unmapped the page),
 * and data_abort_handler's recoverable path takes kernel_lock(). Handlers
 * like get_proc()/get_procs()/proc_get_cmd_safe() copy out under proc_lock,
 * so a fastpath user write would hold proc_lock while acquiring kernel_lock
 * - the inverse of the canonical kernel_lock->proc_lock order used by
 * proc_ipc_close() teardown - deadlocking the two cores (ABBA). Calls that
 * write user buffers (SYS_PROC_GET_CMD, SYS_GET_SYS_INFO, SYS_GET_PROC,
 * SYS_GET_PROCS) therefore stay on the kernel_lock() path below, where the
 * fault handler sees kernel_lock_check() > 0 and never re-takes the lock.
 */
static inline bool svc_is_query_fastpath(int32_t code) {
    switch(code) {
    case SYS_GET_PID:
    case SYS_GET_THREAD_ID:
    case SYS_PROC_GET_UID:
    case SYS_PROC_GET_GID:
    case SYS_IPC_PING:
    case SYS_CORE_PID:
    case SYS_GET_VSYSCALL_INFO:
    case SYS_GET_PROCS_NUM:
        return true;
    default:
        return false;
    }
}

static void sys_kprint(const char* s, uint32_t len) {
    /* s is a user buffer of len bytes; never let the kernel read kernel VA on
       the caller's behalf (isolation invariant, see user_ptr_ok) */
    if(!user_ptr_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)s, len))
        return;
    kout(s, len);
}

static void sys_exit(context_t* ctx, int32_t res) {
    ctx->gpr[0] = 0;
    proc_t* cproc = get_current_proc();
    proc_exit(ctx, cproc, res);
}

static int32_t sys_signal_setup(ewokos_addr_t entry) {
    return proc_signal_setup(entry);
}

static void sys_signal(context_t* ctx, int32_t pid, int32_t sig) {
    ctx->gpr[0] = -1;
    proc_t* proc = proc_get(pid);
    proc_t* cproc = get_current_proc();
    if(proc == NULL || proc->info.uid < 0)
        return;
    if(cproc->info.uid > 0 &&
            cproc->info.uid != proc->info.uid &&
            !proc_cap_check_proc(cproc, pid, CAP_W)) {
        /* cross-user signalling needs a CAP_PROCESS cap on the target
           (CAP_ROOT passes via the built-in bypass) */
        return;
    }

    ctx->gpr[0] = 0;
    if((sig == SYS_SIG_KILL || sig == SYS_SIG_STOP) &&
            proc != cproc &&
            proc->info.state != RUNNING &&
            proc->info.state != READY) {
        proc_exit(ctx, proc, 0);
        return;
    }
    proc_signal_send(ctx, proc, sig, true);
}

static void sys_signal_end(context_t* ctx) {
    proc_signal_end(ctx);
}

static int32_t sys_getpid(int32_t pid) {
    return proc_get_root_pid_visible(pid);
}

static int32_t sys_get_thread_id(void) {
    return proc_get_current_thread_id_safe();
}

static void sys_usleep(context_t* ctx, uint32_t count) {
    proc_t * cproc = get_current_proc();
    /*if(cproc->info.type == TASK_TYPE_PROC && cproc->space->interrupt.state != INTR_STATE_IDLE)
        return;
    */

    /*
     * Only the context actually serving an ipc request may take the
     * "schedule instead of true sleep" fast path (single-task mode only;
     * see proc_ipc_sync_serving()). In multi_task mode the owner proc
     * never serves requests itself, so its main loop and regular worker
     * threads (e.g. netd's net_thread) must still enter real
     * proc_usleep().
     */
    /*if(cproc->info.type == TASK_TYPE_PROC && proc_ipc_sync_serving(cproc)) {
        schedule(ctx);
        return;
    }
        */

    proc_usleep(ctx, count);
}

static ewokos_addr_t sys_malloc(int64_t size) {
    return (ewokos_addr_t)proc_malloc(get_current_proc(), size);
}

static ewokos_addr_t sys_msize(void) {
    return proc_msize(get_current_proc());
}

static void sys_free(ewokos_addr_t p) {
    if(p == 0)
        return;
    proc_free(get_current_proc());
}

static void sys_fork(context_t* ctx) {
    proc_t *proc;
    proc = kfork(ctx, TASK_TYPE_PROC);
    if(proc == NULL) {
        ctx->gpr[0] = -1;
        return;
    }

    memcpy(&proc->ctx, ctx, sizeof(context_t));
    proc->ctx.gpr[0] = 0;
#ifdef ARCH_FPU_STATE_SIZE
    /*
     * The trap frame's fpu region is uninitialized scratch (interrupt.S never
     * fxsave's into it), so the memcpy above left proc->ctx.fpu holding garbage
     * that a later fxrstor would fault on. Capture the live FPU instead: the
     * kernel is -mno-sse, so xmm still holds the forking parent's state, which
     * is exactly what the child should inherit.
     */
    arch_fpu_save(proc->ctx.fpu);
#endif
    ctx->gpr[0] = proc->info.pid;

    if(proc->info.state == CREATED && _core_proc_ready) {
        proc_t* cproc = get_current_proc();

        /*
         * Park both tasks before publishing the clone request. The core
         * daemon wakes them after cloning the userspace process metadata.
         * svc_handler holds kernel_lock across this sequence; event retrieval
         * and wakeup syscalls take that same lock, so they cannot interleave
         * here. Keep the state-before-event ordering explicit as well.
         * kev_push takes proc_lock via proc_wakeup, so do not hold proc_lock
         * around this call.
         */
        cproc->ctx.gpr[0] = proc->info.pid;
        proc_park_clone(proc, proc->info.pid);
        proc_park_clone(cproc, proc->info.pid);

        kev_push(KEV_PROC_CREATED, cproc->info.pid, proc->info.pid, 0);
        schedule(ctx);
    }
}

static void sys_detach(void) {
    proc_t* cproc = get_current_proc();
    cproc->info.father_pid = 0;
}

static void sys_thread(context_t* ctx, ewokos_addr_t entry, ewokos_addr_t func, ewokos_addr_t arg) {
    ctx->gpr[0] = -1;
    proc_t *proc = kfork(ctx, TASK_TYPE_THREAD);
    if(proc == NULL)
        return;
    ctx->gpr[0] = proc->info.pid;

    proc->ctx.pc = entry;
    proc->ctx.lr = entry;
    proc->ctx.gpr[0] = func;
    proc->ctx.gpr[1] = arg;
}

static void sys_waitpid(context_t* ctx, int32_t pid) {
    proc_waitpid(ctx, pid);
}

static void sys_load_elf(context_t* ctx, const char* cmd, int32_t shm_id, uint32_t elf_size) {
    proc_t* cproc = get_current_proc();
    if(shm_id <= 0) {
        printf("Panic: load elf shm_id is invalid!\n");
        ctx->gpr[0] = -1;
        return;
    }

    /* cmd is a user string: reject a kernel-space origin before strlen walks
       it (length is bounded by the PROC_INFO_MAX_CMD_LEN check just below) */
    if(!user_ptr_ok(cproc, (ewokos_addr_t)cmd, 1)) {
        ctx->gpr[0] = -1;
        return;
    }

    if(strlen(cmd) >= PROC_INFO_MAX_CMD_LEN) {
        printf("Panic: proc cmd line too long!\n");
        ctx->gpr[0] = -1;
        return;
    }

    strcpy(cproc->info.cmd, cmd);
    if(proc_load_elf(cproc, shm_id, elf_size) != 0) {
        ctx->gpr[0] = -1;
        return;
    }

    ctx->gpr[0] = 0;
    memcpy(ctx, &cproc->ctx, sizeof(context_t));
}

static int32_t sys_proc_set_uid(int32_t uid) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_has(cproc, CAP_ROOT, 0))
        return -1;
    cproc->info.uid = uid;
    /* becoming a real user revokes every capability on the owner proc */
    proc_cap_on_setuid(proc_get_proc(cproc), uid);
    return 0;
}

static int32_t sys_proc_set_gid(int32_t gid) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_has(cproc, CAP_ROOT, 0))
        return -1;
    cproc->info.gid = gid;
    return 0;
}

static int32_t sys_proc_get_cmd(int32_t pid, char* cmd, int32_t sz) {
    /* cmd is a user buffer of sz bytes that the kernel writes into */
    if(sz < 0 || !user_ptr_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)cmd, (ewokos_addr_t)sz))
        return -1;
    return proc_get_cmd_safe(pid, cmd, sz);
}

static int32_t	sys_get_sys_info(sys_info_t* info, ewokos_addr_t size) {
    /*
     * Legacy ABI: before the size argument existed, callers used
     * syscall1(SYS_GET_SYS_INFO, &info), which passes 0 in arg1.  Treat 0 as
     * "the original sys_info_t" so binaries built against the old header (and
     * machine BSPs still using the raw syscall) keep working.  A non-zero
     * size must still match exactly, so a mismatched caller can neither leave
     * fields stale nor make the kernel write past its buffer.
     */
    if(size == 0)
        size = sizeof(sys_info_t);
    if(info == NULL || size != sizeof(sys_info_t))
        return -1;
    if(!user_ptr_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)info, size))
        return -1;
    memcpy(info, &_sys_info, size);
    info->max_proc_num = _kernel_config.max_proc_num;
    info->max_task_num = _kernel_config.max_task_num;
    info->max_task_per_proc = _kernel_config.max_task_per_proc;
    proc_get_core_runtime_stats(info->core_procs, info->core_idles, info->core_kernels, _sys_info.cores);
    return 0;
}

static int32_t	sys_get_sys_state(sys_state_t* info) {
    if(info == NULL)
        return -1;
    if(!user_ptr_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)info, sizeof(sys_state_t)))
        return -1;

    info->mem.free = get_free_mem_size();
    info->mem.kfree = kmalloc_free_size();
    info->mem.shared = shm_alloced_size();
    info->kernel_usec = _kernel_info.uptime_usec;
    svc_stat_lock();
    info->svc_total = _svc_total;
    memcpy(info->svc_counter, _svc_counter, SYS_CALL_NUM*4);
    svc_stat_unlock();
    return 0;
}

static vsyscall_info_t* sys_get_vsyscall_info(void) {
    return _kernel_info.vsyscall_info;
}

static int32_t sys_shm_get(int32_t id, uint32_t size, int32_t flag) {
    return (int32_t)shm_get(id, size, flag);
}

static void* sys_shm_map(int32_t id) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    void* ret = shm_proc_map(cproc, id);
    return ret;
}

static int32_t sys_shm_unmap(void* p) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    return shm_proc_unmap(cproc, p);
}

static int32_t sys_shm_ctrl(int32_t id, int32_t cmd) {
    return shm_ctrl(id, cmd);
}
        
static ewokos_addr_t sys_dma_alloc(int32_t dma_block_id, uint32_t size) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
        return 0;

    ewokos_addr_t paddr = dma_alloc(dma_block_id, cproc->info.pid, size);
    if(paddr == 0)
        return 0;
    ewokos_addr_t vaddr = dma_v_addr(dma_block_id, paddr);
    if(vaddr == 0)
        return 0;

    map_pages_size(cproc->space->vm, vaddr, paddr, size, AP_RW_RW, PTE_ATTR_SYS_DMA);
    flush_tlb();
    return vaddr;
}

static void sys_dma_free(int32_t dma_block_id, ewokos_addr_t vaddr) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
        return;

    ewokos_addr_t paddr = dma_phy_addr(dma_block_id, vaddr);
    if(paddr == 0)
        return;
    uint32_t size = dma_size(dma_block_id, cproc->info.pid, paddr);
    dma_free(dma_block_id, cproc->info.pid, paddr);

    unmap_pages(cproc->space->vm, vaddr, size/PAGE_SIZE);
    flush_tlb();
}

/*
 * Peer-side voluntary unmap of a cross-proc dma mapping installed by
 * SYS_MEM_MAP on a sys_dma range. This is the protocol half of the
 * dma peer-map tracking: a well-behaved peer (g2dd) drops the mapping
 * when it is done with a client's canvas, so the client's dma_release
 * never has to force-revoke it mid-use. Returns 0 when a tracked mapping
 * was dropped, -1 when the caller had no such mapping.
 */
/* Cacheable read alias of a sys_dma buffer in the mirror window above the
   NC pool (see SYS_DMA_MAP_CACHED in syscalls.h).  The GPU is not CPU-cache
   coherent on Orin, so the pool itself stays NC; this alias only accelerates
   CPU reads, bracketed by SYS_DMA_SYNC invalidate. */
static ewokos_addr_t sys_dma_map_cached(ewokos_addr_t vaddr, uint32_t size) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL || size == 0)
        return 0;
    if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
        return 0;
    size = ALIGN_UP(size, PAGE_SIZE);
    if(vaddr < _sys_info.sys_dma.v_base ||
            vaddr + size > (_sys_info.sys_dma.v_base + _sys_info.sys_dma.size))
        return 0;
    ewokos_addr_t phy = resolve_phy_address(cproc->space->vm, vaddr);
    if(phy == 0)
        return 0;
    ewokos_addr_t alias = vaddr + _sys_info.sys_dma.size;
    map_pages_size(cproc->space->vm, alias, phy, size, AP_RW_RW, PTE_ATTR_WRBACK);
    flush_tlb();
    if(dma_peer_map_by_paddr(cproc->info.pid, alias, phy, size) == -2) {
        unmap_pages(cproc->space->vm, alias, size / PAGE_SIZE);
        flush_tlb();
        return 0;
    }
    return alias;
}

static int32_t sys_dma_unmap(ewokos_addr_t vaddr) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL)
        return -1;
    return dma_peer_unmap(cproc->info.pid, vaddr);
}

static int32_t sys_dma_set(ewokos_addr_t phy_base, uint32_t size, bool shared) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL)
        return -1;
    if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
        return -1;
    return dma_set(cproc->info.pid, phy_base, phy_base, size, shared);
}

static ewokos_addr_t sys_dma_phy(int32_t dma_block_id, ewokos_addr_t vaddr) {
    return dma_phy_addr(dma_block_id, vaddr);
}

static ewokos_addr_t sys_shm_contig_phy(int32_t shm_id, ewokos_addr_t vaddr) {
    return shm_contig_phy_addr(shm_id, vaddr);
}

static ewokos_addr_t sys_mem_map(ewokos_addr_t vaddr, ewokos_addr_t paddr, uint32_t size) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    uint32_t attr;
    int32_t is_normal_ram;
    if(size == 0)
        return 0;

    /*
     * Constrain the caller-chosen virtual target. sys_mem_map legitimately
     * maps device memory into the kernel-half device windows (MMIO at
     * _sys_info.mmio.v_base, and DMA/framebuffer above it), which sit FAR above
     * the kernel's own image - so the target must NOT be restricted to user VA.
     * What it must never do is overlap the kernel's private core: the image,
     * vsyscall page, page directories, allocable dirs and kmalloc arena, which
     * are contiguous in [KERNEL_BASE, KMALLOC_END). Remapping over those would
     * let a CAP_FRAME/CAP_DMA holder rewrite kernel text or page tables. The
     * device windows and any user VA both fall outside that range and pass.
     */
    {
        ewokos_addr_t mend = vaddr + ALIGN_UP(size, PAGE_SIZE);
        if(mend < vaddr) /* wrap-around */
            return 0;
        if(vaddr < KMALLOC_END && mend > KERNEL_BASE)
            return 0; /* range overlaps the kernel core */
    }

    /*
     * The sys_dma pool is reserved driver memory carved out below the
     * allocable heap. dma_alloc() maps its buffer only into the caller,
     * so another root daemon (g2dd attaching a client's dma canvas) must
     * be able to map the same physical range into itself. Same NOCACHE
     * attribute as sys_dma_alloc() to avoid cache aliasing between the
     * two mappings.
     */
    if(paddr >= _sys_info.sys_dma.phy_base &&
            (paddr + size) <= (_sys_info.sys_dma.phy_base + _sys_info.sys_dma.size)) {
        /* peer mappings into the sys_dma pool are DMA authority */
        if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
            return 0;
        size = ALIGN_UP(size, PAGE_SIZE);
        map_pages_size(cproc->space->vm, vaddr, paddr, size, AP_RW_RW, PTE_ATTR_SYS_DMA);
        flush_tlb();
        /*
         * Record the cross-proc mapping so the owner's dma_release() can
         * revoke it when the owner dies; without this the physical range
         * becomes reusable while this peer still has it mapped (g2dd
         * attaching a client's dma canvas). -2 means the tracking table is
         * full: refuse and roll back rather than leave an unrevocable
         * mapping. -1 (range not inside a live allocation) is allowed and
         * simply untracked - there is no owner to attribute it to.
         */
        if(dma_peer_map_by_paddr(cproc->info.pid, vaddr, paddr, size) == -2) {
            unmap_pages(cproc->space->vm, vaddr, size / PAGE_SIZE);
            flush_tlb();
            return 0;
        }
        return vaddr;
    }

    /*allocatable memory can only mapped by kernel,
    userspace can map upper address such as MMIO/FRAMEBUFFER... */
    if(check_mem_map_arch(paddr, size) != 0) {
        return 0;
    }
    /* MMIO/framebuffer mappings need a covering CAP_FRAME cap with CAP_W
       (CAP_ROOT bypasses, keeping every root driver working) */
    if(!proc_cap_check_frame(cproc, paddr, size, CAP_W))
        return 0;
    size = ALIGN_UP(size, PAGE_SIZE);

    /*
     * RAM (framebuffer) -> Normal Non-Cacheable: writes bypass cache
     * so the HVS DMA sees them in DRAM; unlike Device-nGnRE the CPU
     * may combine consecutive stores into burst transactions.
     * MMIO / reserved carveouts -> Device-nGnRE: strict ordering for
     * register or firmware-owned regions.
     */
    attr = PTE_ATTR_DEV;
    is_normal_ram = mem_map_is_normal_ram_arch(paddr, size);
    if(is_normal_ram)
        attr = PTE_ATTR_NOCACHE;
    map_pages_size(cproc->space->vm, vaddr, paddr, size, AP_RW_RW, attr);
    flush_tlb();
    return vaddr;
}

/*
 * SYS_MEM_MAP deliberately has no kernel-side allocation object: device and
 * firmware-owned ranges can be mapped at caller-selected virtual addresses.
 * Provide the matching voluntary teardown so a short-lived bootstrap mapping
 * cannot survive exec and pin firmware-owned RAM forever.  This only removes
 * PTEs from the calling address space; physical pages remain owned by the
 * caller of the mapping API (qcom8gen3_release_ramdisk() handles RAM reclamation).
 */
static int32_t sys_mem_unmap(ewokos_addr_t vaddr, uint32_t size) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    ewokos_addr_t start;
    ewokos_addr_t end;
    uint64_t bytes;

    if(cproc == NULL || cproc->space == NULL || size == 0)
        return -1;
    start = ALIGN_DOWN(vaddr, PAGE_SIZE);
    bytes = (uint64_t)(vaddr - start) + (uint64_t)size;
    end = start + ALIGN_UP(bytes, PAGE_SIZE);
    if(end < start)
        return -1;
    if(start < KMALLOC_END && end > KERNEL_BASE)
        return -1;

    unmap_pages(cproc->space->vm, start,
            (uint32_t)((end - start) / PAGE_SIZE));
    flush_tlb_range(start, (uint32_t)((end - start) / PAGE_SIZE));
    return 0;
}

static void sys_ipc_setup(context_t* ctx, ewokos_addr_t entry, ewokos_addr_t extra_data, uint32_t flags) {
    ctx->gpr[0] = proc_ipc_setup(ctx, entry, extra_data, flags);
}

/*
 * The core logic of SYS_IPC_CALL / GET_RETURN / GET_ARG / SET_RETURN /
 * END / DISABLE / ENABLE lives in kernel/ipc.c (proc_ipc_*); the syscall
 * table below dispatches into those directly.
 */

static int32_t sys_proc_ping(int32_t pid) {
    return proc_get_ready_ping_safe(pid);
}

static void sys_proc_priority(int32_t pid, uint32_t priority) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_check_proc(cproc, pid, CAP_W))
        return;

    proc_t* proc = proc_get(pid);
    if(proc == NULL)
        return;
    proc->info.priority = priority;
}

static void sys_proc_ready_ping(void) {
    proc_t* proc = proc_get_proc(get_current_proc());
    proc->space->ready_ping = true;
}

static void sys_get_kevent(context_t* ctx, kevent_t* kev) {
    ctx->gpr[0] = -1;
    /* kev is a user buffer the kernel writes an event into */
    if(!user_ptr_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)kev, sizeof(kevent_t)))
        return;
    if(kev_pop(kev) != 0) {
        //proc_block_on(ctx, -1, (uint32_t)kev_init);
        return;
    }
    ctx->gpr[0] = 0;
}

static proc_block_event_t* get_block_evt(proc_t* proc, uint32_t event) {
    if(proc == NULL || event == 0)
        return NULL;

    for(int32_t i=0; i<BLOCK_EVT_MAX; i++) {
        proc_block_event_t* block_evt = &proc->space->block_events[i];
        if(block_evt->event == event)
            return block_evt;
    }
    return NULL;
}

static void set_block_evt(proc_t* proc, uint32_t event) {
    if(proc == NULL || event == 0)
        return;

    for(int32_t i=0; i<BLOCK_EVT_MAX; i++) {
        proc_block_event_t* block_evt = &proc->space->block_events[i];
        if(block_evt->event == 0) {
            block_evt->event = event;
            block_evt->refs = 0;
            break;
        }
    }
}

static void sys_proc_block(context_t* ctx, ewokos_addr_t token) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL)
        return;

    /*
     * Don't block the context while it synchronously serves an ipc request
     * (single-task mode only - there the server's main context is hijacked
     * and blocking it would strand the restore state machine). multi_task
     * worker threads are independent contexts and are allowed to block; the
     * client simply keeps waiting, and the watchdog freezes while parked.
     */
    if(proc_ipc_sync_serving(cproc)) {
        schedule(ctx);
        return;
    }

    proc_block_by(ctx, cproc, token);
}

static void sys_proc_block_timeout(context_t* ctx, ewokos_addr_t token, uint32_t timeout_usec) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL)
        return;

    /* Same guard as sys_proc_block(): never park a hijacked single-task IPC
     * service context; just yield and let the caller re-check. */
    if(proc_ipc_sync_serving(cproc)) {
        schedule(ctx);
        return;
    }

    proc_block_by_timeout(ctx, cproc, token, timeout_usec);
}

static void sys_proc_wakeup(context_t* ctx, int32_t pid, ewokos_addr_t token) {
    (void)ctx;
    proc_t* cproc = proc_get_proc(get_current_proc());
    proc_t* proc = proc_get(pid);
    /*
     * Non-root may only wake a same-uid peer (same rule as sys_signal):
     * the shm-pipe data plane relies on reader/writer waking each other
     * directly with proc_wakeup_by(), and both ends of a pipe normally
     * run as the same user. Cross-user wakes stay root-only.
     */
    if(cproc->info.uid > 0 &&
            (proc == NULL || cproc->info.uid != proc->info.uid)) {
        /* CAP_PROCESS/CAP_W on the target overrides the same-uid rule */
        if(proc == NULL || !proc_cap_check_proc(cproc, pid, CAP_W))
            return;
    }
    proc_wakeup_by(proc, token);
}

static void sys_core_proc_ready(void) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_has(cproc, CAP_ROOT, 0))
        return;
    _core_proc_ready = true;
    proc_set_core_pid_safe(cproc->info.pid);
}

static int32_t sys_core_proc_pid(void) {
    return proc_get_core_pid_safe();
}

static int32_t sys_get_kernel_tic(uint32_t* sec, uint32_t* hi, uint32_t* low) {
    if(sec != NULL)
        *sec = _kernel_info.uptime_sec;
    if(hi != NULL) 
        *hi = _kernel_info.uptime_usec >> 32;
    if(low != NULL)
        *low = _kernel_info.uptime_usec & 0xffffffff;
    return 0;
}

static int32_t sys_interrupt_setup(uint32_t interrupt, ewokos_addr_t entry, ewokos_addr_t data) {
    proc_t * cproc = get_current_proc();
    if(!proc_cap_check_irq(cproc, interrupt, CAP_W))
        return -1;
    return interrupt_setup(cproc, interrupt, entry, data);
}

static void sys_interrupt_end(context_t* ctx) {
    interrupt_end(ctx);
}

static inline void sys_soft_int(context_t* ctx, int32_t to_pid, ewokos_addr_t entry, ewokos_addr_t data) {
    ctx->gpr[0] = 0;
    proc_t* proc = proc_get_proc(get_current_proc());
    if(!proc_cap_has(proc, CAP_IRQ, CAP_X))
        ctx->gpr[0] = -2;
    interrupt_soft_send(ctx, to_pid, entry, data);
}

static inline int32_t sys_proc_uuid(int32_t pid) {
    proc_t* proc = proc_get(pid);
    if(proc == NULL)
        return 0;
    return proc->info.uuid;
}

static inline void sys_mmio_rw(ewokos_addr_t arg0, uint32_t arg1, uint32_t arg2, context_t* ctx){
        volatile uint32_t *reg = (volatile uint32_t *)arg0;
        uint32_t val = arg1;
        uint32_t mask = arg2;

        if(arg0 >= MMIO_BASE && arg0 < (MMIO_BASE + _sys_info.mmio.size)) {
        /* kernel-mediated mmio writes need CAP_FRAME/CAP_W on the backing
           physical range; previously any user proc could poke any register */
        ewokos_addr_t paddr = arg0 - _sys_info.mmio.v_base + _sys_info.mmio.phy_base;
        if(!proc_cap_check_frame(get_current_proc(), paddr, sizeof(uint32_t), CAP_W)) {
            ctx->gpr[0] = 0;
            return;
        }
        *reg &= ~(mask);
        *reg |= (val & mask);
        ctx->gpr[0] = *reg;
    }
}

/*
 * SYS_CACHE_SYNC: publish user-written bytes to the instruction-fetch path.
 *
 * boot.S leaves SCTLR_EL1.UCI clear, so EL0 cannot execute DC CIVAC / IC IVAU
 * at all - the attempt traps. A dynamic loader (dlopen) or a JIT that has just
 * written machine code therefore has no way to make it executable on its own.
 * The kernel already performs exactly this sequence when it installs a new
 * process image (see proc_load_segment / proc_load_elf in proc.c: clean each
 * executable chunk to PoU through the kernel alias, then drop the I-cache on
 * every core); this exposes the same sequence for an arbitrary user range.
 *
 * The range is walked in page-sized chunks through the kernel alias rather
 * than the caller's own mapping, because that mapping may be read-only by the
 * time the loader asks for the sync. Unmapped pages are skipped: nothing was
 * written there, and dereferencing the P2V(0) that resolve_kernel_address
 * would hand back for them would touch the kernel image instead.
 *
 * invalidate_icache_all() is an inner-shareable broadcast (ICIALLUIS on
 * aarch64), so a core other than the one running this syscall cannot keep
 * fetching a stale line of the same physical page either.
 */
static int32_t sys_cache_sync(ewokos_addr_t vaddr, uint32_t size) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    if(size == 0)
        return 0;
    /* never let a caller steer the clean over kernel VA (see user_ptr_ok) */
    if(!user_ptr_ok(cproc, vaddr, size))
        return -1;

    ewokos_addr_t cur = vaddr;
    ewokos_addr_t stop = vaddr + size;
    while(cur < stop) {
        uint32_t chunk = (uint32_t)(PAGE_SIZE - (cur & (PAGE_SIZE - 1)));
        if((ewokos_addr_t)chunk > stop - cur)
            chunk = (uint32_t)(stop - cur);
        if(resolve_phy_address(cproc->space->vm, cur) != 0)
            dcache_clean_code_range((const void*)resolve_kernel_address(cproc->space->vm, cur), chunk);
        cur += chunk;
    }
    invalidate_icache_all();
    return 0;
}

/*
 * SYS_DMA_SYNC: cache coherency for a user DMA range, walked through the
 * kernel alias (the caller's mapping may be Device/NC). op0 clean+invalidate
 * publishes CPU-written bytes to PoC before the device reads them; op1
 * invalidate-only drops stale CPU lines after the device wrote so the next
 * read fetches device data (a clean here would write the CPU's old bytes back
 * over the device's). EL0 cannot execute DC CVAC/IVAC itself.
 */
static int32_t sys_dma_sync(ewokos_addr_t vaddr, uint32_t size, uint32_t op) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    if(size == 0)
        return 0;
    if(!proc_cap_has(cproc, CAP_DMA, CAP_W))
        return -1;
    /* The sys_dma window lives in kernel-half VA but is mapped AP_RW_RW for
       DMA-authorized procs, so user_ptr_ok() (which rejects kernel VA) cannot
       validate it. Restrict the sync to that window instead. */
    ewokos_addr_t end = vaddr + size;
    if(end < vaddr)
        return -1;
    /* accept the NC pool and its cacheable mirror window (MAP_CACHED) */
    if(vaddr < _sys_info.sys_dma.v_base ||
            end > (_sys_info.sys_dma.v_base + 2 * _sys_info.sys_dma.size))
        return -1;

    ewokos_addr_t cur = vaddr;
    ewokos_addr_t stop = vaddr + size;
    while(cur < stop) {
        uint32_t chunk = (uint32_t)(PAGE_SIZE - (cur & (PAGE_SIZE - 1)));
        if((ewokos_addr_t)chunk > stop - cur)
            chunk = (uint32_t)(stop - cur);
        ewokos_addr_t phy = resolve_phy_address(cproc->space->vm, cur);
        if(phy != 0) {
            /* The sys_dma pool is identity-mapped (VA==phy) and excluded from
               the P2V allocable direct map, so P2V(phy) would be unmapped. */
            ewokos_addr_t kva;
            if(phy >= _sys_info.sys_dma.phy_base &&
                    phy < (_sys_info.sys_dma.phy_base + _sys_info.sys_dma.size))
                kva = phy;
            else
                kva = P2V(phy);
            if(op == 1)
                dcache_inval_range((const void*)kva, chunk);
            else
                dcache_flush_range((const void*)kva, chunk);
        }
        cur += chunk;
    }
    return 0;
}

/*
 * SYS_MMAP_ANON / SYS_MPROTECT / SYS_MUNMAP: the anonymous user-mapping window.
 *
 * These give a dynamic loader memory that is NOT the sbrk heap and that has
 * real per-page permissions, so a dlopen()'d object's text segment can end up
 * read-only-and-executable while its data segment stays writable (W^X). The
 * heap cannot express that - every heap page is RW+X - so plugin code used to
 * share pages with malloc's free lists, one overflow away from being arbitrary
 * instructions. See DL_WINDOW_* in <mm/mmu.h> for the reservation and
 * src/mm/mmu.c for the allocator.
 *
 * All three run under kernel_lock() (none is in svc_is_query_fastpath), which
 * is what serialises them against the fault handler's copy_on_write() and
 * against another thread of the same proc mapping the same window.
 *
 * SYS_MMAP_ANON returns 0 rather than an error code on failure, because 0 can
 * never be a window address and libc reads it as "no window here, fall back to
 * the heap emulation". The window is now enabled on every architecture, so the
 * normal path is dl_window_alloc() below; the 0-return only triggers when the
 * window is exhausted (all slots committed) or on a kernel older than these
 * three calls, and in both cases libc transparently falls back to the heap.
 */
static ewokos_addr_t sys_mmap_anon(uint32_t size, uint32_t prot) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return 0;
#if DL_WINDOW_SLOTS > 0
    return dl_window_alloc(cproc->space, size, prot);
#else
    /* Defensive fallback only: DL_WINDOW_SIZE is unconditional now, so
       DL_WINDOW_SLOTS is always >0 and this branch is never taken on a real
       target. Kept so the file still compiles if the window is ever disabled;
       returning 0 makes libc fall back to its heap emulation. */
    (void)size; (void)prot;
    return 0;
#endif
}

static int32_t sys_mprotect(ewokos_addr_t vaddr, uint32_t size, uint32_t prot) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
#if DL_WINDOW_SLOTS > 0
    return dl_window_protect(cproc->space, vaddr, size, prot);
#else
    (void)vaddr; (void)size; (void)prot;
    return -1;
#endif
}

static int32_t sys_munmap(ewokos_addr_t vaddr, uint32_t size) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
#if DL_WINDOW_SLOTS > 0
    return dl_window_free(cproc->space, vaddr, size);
#else
    (void)vaddr; (void)size;
    return -1;
#endif
}

static inline void _svc_handler(int32_t code, ewokos_addr_t arg0, ewokos_addr_t arg1, ewokos_addr_t arg2, context_t* ctx) {
    switch(code) {
    case SYS_PLATFORM_CTL:
        ctx->gpr[0] = (ewokos_addr_t)-1;
        if(proc_cap_has(proc_get_proc(get_current_proc()), CAP_ROOT, 0))
            ctx->gpr[0] = platform_control_arch(arg0, arg1, arg2);
        return;
    case SYS_EXIT:
        sys_exit(ctx, arg0);
        return;
    case SYS_SIGNAL_SETUP:
        sys_signal_setup(arg0);
        return;
    case SYS_SIGNAL:
        sys_signal(ctx, arg0, arg1);
        return;
    case SYS_SIGNAL_END:
        sys_signal_end(ctx);
        return;
    case SYS_MALLOC_EXPAND:
        ctx->gpr[0] = sys_malloc(arg0);
        return;
    case SYS_MALLOC_RELEASE:
        ctx->gpr[0] = (ewokos_addr_t)proc_release_mem(get_current_proc(), arg0, arg1);
        return;
    case SYS_MALLOC_SIZE:
        ctx->gpr[0] = sys_msize();
        return;
    case SYS_FREE:
        sys_free(arg0);
        return;
    case SYS_GET_PID:
        ctx->gpr[0] = sys_getpid(arg0);
        return;
    case SYS_GET_THREAD_ID:
        ctx->gpr[0] = sys_get_thread_id();
        return;
    case SYS_USLEEP:
        sys_usleep(ctx, (uint32_t)arg0);
        return;
    case SYS_EXEC_ELF:
        sys_load_elf(ctx, (const char*)arg0, (void*)arg1, (uint32_t)arg2);
        return;
    case SYS_FORK:
        sys_fork(ctx);
        return;
    case SYS_DETACH:
        sys_detach();
        return;
    case SYS_WAIT_PID:
        sys_waitpid(ctx, arg0);
        return;
    case SYS_YIELD: 
        schedule(ctx);
        return;
    case SYS_PROC_SET_UID: 
        ctx->gpr[0] = sys_proc_set_uid(arg0);
        return;
    case SYS_PROC_GET_UID: 
        ctx->gpr[0] = proc_get_current_uid_safe();
        return;
    case SYS_PROC_SET_GID: 
        ctx->gpr[0] = sys_proc_set_gid(arg0);
        return;
    case SYS_PROC_GET_GID: 
        ctx->gpr[0] = proc_get_current_gid_safe();
        return;
    case SYS_PROC_GET_CMD: 
        ctx->gpr[0] = sys_proc_get_cmd(arg0, (char*)arg1, arg2);
        return;
    case SYS_GET_SYS_INFO:
        ctx->gpr[0] = sys_get_sys_info((sys_info_t*)arg0, arg1);
        return;
    case SYS_GET_SYS_STATE:
        ctx->gpr[0] = sys_get_sys_state((sys_state_t*)arg0);
        return;
    case SYS_GET_VSYSCALL_INFO:
        ctx->gpr[0] = (ewokos_addr_t)sys_get_vsyscall_info();
        return;
    case SYS_GET_PROC: 
        ctx->gpr[0] = (int32_t)get_proc(arg0, (procinfo_t*)arg1);
        return;
    case SYS_GET_PROCS_NUM: 
        ctx->gpr[0] = (int32_t)get_procs_num();
        return;
    case SYS_GET_PROCS: 
        ctx->gpr[0] = (int32_t)get_procs(arg0, (procinfo_t*)arg1);
        return;
    case SYS_PROC_SHM_GET:
        ctx->gpr[0] = (int32_t)sys_shm_get(arg0, arg1, arg2);
        return;
    case SYS_PROC_SHM_MAP:
        ctx->gpr[0] = (ewokos_addr_t)sys_shm_map(arg0);
        return;
    case SYS_PROC_SHM_UNMAP:
        ctx->gpr[0] = sys_shm_unmap((void*)arg0);
        return;
    case SYS_PROC_SHM_CTRL:
        ctx->gpr[0] = sys_shm_ctrl(arg0, arg1);
        return;
    case SYS_SHM_CONTIG_PHY_ADDR:
        ctx->gpr[0] = sys_shm_contig_phy(arg0, (ewokos_addr_t)arg1);
        return;
    case SYS_THREAD:
        sys_thread(ctx, arg0, arg1, arg2);
        return;
    case SYS_KPRINT:
        sys_kprint((const char*)arg0, arg1);
        return;
    case SYS_MEM_MAP:
        ctx->gpr[0] = sys_mem_map(arg0, arg1, (uint32_t)arg2);
        return;
    case SYS_MEM_UNMAP:
        ctx->gpr[0] = sys_mem_unmap(arg0, (uint32_t)arg1);
        return;
    case SYS_DMA_ALLOC:
        ctx->gpr[0] = sys_dma_alloc(arg0, (uint32_t)arg1);
        return;
    case SYS_DMA_FREE:
        sys_dma_free(arg0, arg1);
        return;
    case SYS_DMA_SET:
        ctx->gpr[0] = sys_dma_set((ewokos_addr_t)arg0, (uint32_t)arg1, arg2);
        return;
    case SYS_DMA_PHY_ADDR:
        ctx->gpr[0] = sys_dma_phy(arg0, (ewokos_addr_t)arg1);
        return;
    case SYS_DMA_UNMAP:
        ctx->gpr[0] = sys_dma_unmap((ewokos_addr_t)arg0);
        return;
    case SYS_CAP_MINT:
        ctx->gpr[0] = proc_cap_mint((uint32_t)arg0, (uint32_t)arg1, (cap_mint_arg_t*)arg2);
        return;
    case SYS_CAP_REVOKE:
        ctx->gpr[0] = proc_cap_revoke((uint32_t)arg0);
        return;
    case SYS_CAP_GRANT:
        ctx->gpr[0] = proc_cap_grant((int32_t)arg0, (uint32_t)arg1, (uint32_t)arg2);
        return;
    case SYS_CAP_GET:
        ctx->gpr[0] = proc_cap_get((int32_t)arg0, (cap_info_t*)arg1);
        return;
    case SYS_CAP_POLICY_ADD:
        ctx->gpr[0] = proc_cap_policy_add((const cap_policy_add_t*)arg0);
        return;
    case SYS_IPC_SETUP:
        sys_ipc_setup(ctx, arg0, arg1, arg2);
        return;
    case SYS_IPC_CALL:
        proc_ipc_call(ctx, arg0, arg1, (proto_t*)arg2);
        return;
    case SYS_IPC_GET_RETURN:
        proc_ipc_get_return(ctx, arg0, (uint32_t)arg1, (proto_t*)arg2);
        return;
    case SYS_IPC_SET_RETURN:
        proc_ipc_set_return((uint32_t)arg0, (proto_t*)arg1);
        return;
    case SYS_IPC_END:
        proc_ipc_end(ctx);
        return;
    case SYS_IPC_GET_ARG:
        ctx->gpr[0] = proc_ipc_get_arg((uint32_t)arg0, (int32_t*)arg1, (proto_t*)arg2);
        return;
    case SYS_IPC_PING:
        ctx->gpr[0] = sys_proc_ping(arg0);
        return;
    case SYS_IPC_READY:
        sys_proc_ready_ping();
        return;
    case SYS_GET_KEVENT:
        sys_get_kevent(ctx, (kevent_t*)arg0);
        return;
    case SYS_WAKEUP:
        sys_proc_wakeup(ctx, arg0, (uint32_t)arg1);
        return;
    case SYS_BLOCK:
        sys_proc_block(ctx, (uint32_t)arg0);
        return;
    case SYS_BLOCK_TIMEOUT:
        sys_proc_block_timeout(ctx, (uint32_t)arg0, (uint32_t)arg1);
        return;
    case SYS_CORE_READY:
        sys_core_proc_ready();
        return;
    case SYS_CORE_PID:
        ctx->gpr[0] = sys_core_proc_pid();
        return;
    case SYS_IPC_DISABLE:
        ctx->gpr[0] = proc_ipc_disable();
        return;
    case SYS_IPC_ENABLE:
        proc_ipc_enable();
        return;
    case SYS_INTR_SETUP:
                ctx->gpr[0] = sys_interrupt_setup((uint32_t)arg0, arg1, arg2);
        return;
    case SYS_INTR_END:
        sys_interrupt_end(ctx);
        return;
    case SYS_SEMAPHORE_ALLOC:
        ctx->gpr[0] = semaphore_alloc();
        return;
    case SYS_SEMAPHORE_ALLOC_COUNT:
        ctx->gpr[0] = semaphore_alloc_count((int32_t)arg0);
        return;
    case SYS_SEMAPHORE_FREE:
        semaphore_free(arg0);
        return;
    case SYS_SEMAPHORE_ENTER:
        semaphore_enter(ctx, arg0);
        return;
    case SYS_SEMAPHORE_ENTER_TIMEOUT:
        semaphore_enter_timeout(ctx, arg0, (uint32_t)arg1);
        return;
    case SYS_SEMAPHORE_TRY_ENTER:
        semaphore_try_enter(ctx, arg0);
        return;
    case SYS_SEMAPHORE_GET_COUNT:
        ctx->gpr[0] = semaphore_get_count(arg0);
        return;
    case SYS_SEMAPHORE_QUIT:
        ctx->gpr[0] = semaphore_quit(arg0);
        return;
    case SYS_SOFT_INT:
        sys_soft_int(ctx, arg0, arg1, arg2);
        return;
    case SYS_V2P:
        ctx->gpr[0] = V2P(arg0);
        return;
    case SYS_P2V:
        ctx->gpr[0] = P2V(arg0);
        return;
    case SYS_MMIO_RW:
                sys_mmio_rw(arg0, (uint32_t)arg1, (uint32_t)arg2, ctx);
        return;
    case SYS_PROC_PRIORITY:
        sys_proc_priority(arg0, (uint32_t)arg1);
        return;
    case SYS_CACHE_SYNC:
        ctx->gpr[0] = sys_cache_sync(arg0, (uint32_t)arg1);
        return;
    case SYS_DMA_SYNC:
        ctx->gpr[0] = sys_dma_sync(arg0, (uint32_t)arg1, (uint32_t)arg2);
        return;
    case SYS_DMA_MAP_CACHED:
        ctx->gpr[0] = sys_dma_map_cached(arg0, (uint32_t)arg1);
        return;
    case SYS_MMAP_ANON:
        ctx->gpr[0] = sys_mmap_anon((uint32_t)arg0, (uint32_t)arg1);
        return;
    case SYS_MPROTECT:
        ctx->gpr[0] = sys_mprotect(arg0, (uint32_t)arg1, (uint32_t)arg2);
        return;
    case SYS_MUNMAP:
        ctx->gpr[0] = sys_munmap(arg0, (uint32_t)arg1);
        return;
    }
}

inline void svc_handler(int32_t code, ewokos_addr_t arg0, ewokos_addr_t arg1, ewokos_addr_t arg2, context_t* ctx) {
    __irq_disable();
    svc_account(code);
    if(svc_is_query_fastpath(code)) {
        _svc_handler(code, arg0, arg1, arg2, ctx);
        return;
    }
    kernel_lock();
    /*
     * The calling task may already have been terminated (ZOMBIE/UNUSED) by
     * another core - e.g. its father proc exited, or it was killed - while it
     * was still running in userspace on THIS core. Nothing forces it off the
     * cpu immediately, so it can trap into a syscall before the next
     * reschedule, and get_current_proc() then returns NULL. Dispatching the
     * syscall on such a dead context makes every handler that dereferences the
     * current proc (proc_ipc_call and many others) fault on a NULL pointer.
     * Mirror what the timer-interrupt path already does safely through
     * schedule()/proc_switch(): never resume a terminated context, schedule
     * away instead and leave the dead task for the reaper.
     */
    if(get_current_proc() == NULL) {
        schedule(ctx);
        kernel_unlock();
        return;
    }
    _svc_handler(code, arg0, arg1, arg2, ctx);
    kernel_unlock();
}
