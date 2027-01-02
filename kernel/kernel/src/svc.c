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
#include <kernel/trace.h>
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

__attribute__((weak)) bool platform_user_mem_window_ok(ewokos_addr_t address,
        ewokos_addr_t bytes) {
    (void)address; (void)bytes;
    return true;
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
    case SYS_IDLE_WFI:
        return true;
    default:
        return false;
    }
}

/* One SYS_KPRINT is written to the uart with interrupts off and the kernel
 * lock held, so a single call is capped; a longer buffer is truncated and the
 * written length returned. */
#define SYS_KPRINT_MAX (16*1024)

static int32_t sys_kprint(const char* s, uint32_t len) {
    if(len == 0)
        return 0;
    if(len > SYS_KPRINT_MAX)
        len = SYS_KPRINT_MAX;
    /* s is a user buffer of len bytes; never let the kernel read kernel VA on
       the caller's behalf (isolation invariant, see user_ptr_ok), nor fault on
       an unmapped page while it holds the uart lock */
    if(!user_read_ok(get_current_proc(), (ewokos_addr_t)s, len)) {
        return -1;
    }
    kout(s, len);
    return (int32_t)len;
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
    /*
     * KILL and STOP end the target; they are not a request it may fail to
     * hear. A task that is not runnable is ended here, and so is one with
     * no handler to deliver to: the entry belongs to an image and is not
     * inherited, so a fork child has none until it has exec'ed and its libc
     * has started. Those used to get -1 whenever they were runnable - a
     * child spinning after fork could not be killed at all.
     */
    if((sig == SYS_SIG_KILL || sig == SYS_SIG_STOP) &&
            proc != cproc &&
            ((proc->info.state != RUNNING &&
              proc->info.state != READY) ||
             proc->space == NULL ||
             proc->space->signal.entry == 0)) {
        proc_exit(ctx, proc, 0);
        return;
    }
    /* on success ctx may already be the target's frame: only a refusal,
       which never switches, writes the result here */
    if(proc_signal_send(ctx, proc, sig, true) != 0)
        ctx->gpr[0] = -1;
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

    /* written before the switch: ctx is the next task's frame afterwards */
    ctx->gpr[0] = 0;
    proc_usleep(ctx, count);
}

static ewokos_addr_t sys_malloc(int64_t size) {
    return (ewokos_addr_t)proc_malloc(get_current_proc(), size);
}

static ewokos_addr_t sys_msize(void) {
    return proc_msize(get_current_proc());
}

static int32_t sys_free(ewokos_addr_t p) {
    if(p == 0)
        return -1;
    proc_free(get_current_proc());
    return 0;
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
         * kev_proc_created takes proc_lock via proc_wakeup, so do not hold
         * proc_lock around this call.
         */
        cproc->ctx.gpr[0] = proc->info.pid;
        proc_park_clone(proc, proc->info.pid);
        proc_park_clone(cproc, proc->info.pid);

        kev_proc_created(proc, cproc->info.pid);
        schedule(ctx);
    }
}

static int32_t sys_detach(void) {
    proc_t* cproc = get_current_proc();
    /* A thread's father_pid is its owner link: proc_get_proc() walks it to
       find the address-space owner, so clearing it would re-parent the thread
       onto pid 0. Only a process may detach from its parent. */
    if(cproc->info.type != TASK_TYPE_PROC)
        return -1;
    cproc->info.father_pid = 0;
    return 0;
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

static void sys_exec_img(context_t* ctx, const char* cmd, int32_t shm_id, const exec_img_t* uimg) {
    proc_t* cproc = get_current_proc();
    char kcmd[PROC_INFO_MAX_CMD_LEN];
    ctx->gpr[0] = -1;
    if(shm_id <= 0)
        return;

    /* exec replaces the whole address space, so only its owner may ask for
       it: a thread would free the heap the rest of the process runs on */
    if(cproc->info.type != TASK_TYPE_PROC)
        return;

    /* cmd is a user string: bound and validate the scan, then keep a kernel
       copy - the old image (cmd included) is gone once the load starts */
    int32_t len = user_strnlen(cproc, cmd, PROC_INFO_MAX_CMD_LEN);
    if(len < 0)
        return;
    memcpy(kcmd, cmd, (uint32_t)len);
    kcmd[len] = 0;

    /* the descriptor is a user struct: copy it out before anything is
       acted on, so what is validated is what is loaded even if the caller
       (or another thread) rewrites it afterwards. Too big for the SVC
       stack - heap-copy it. */
    if(!user_ptr_ok(cproc, (ewokos_addr_t)uimg, sizeof(exec_img_t)))
        return;
    exec_img_t* kimg = (exec_img_t*)kmalloc(sizeof(exec_img_t));
    if(kimg == NULL)
        return;
    memcpy(kimg, uimg, sizeof(exec_img_t));

    int32_t res = proc_load_image(cproc, kcmd, shm_id, kimg);
    kfree(kimg);
    if(res != 0) {
        /* A rejected image leaves the caller untouched and just fails the
           call. Once the old image has been torn down there is nothing to
           return to: end the process instead of resuming it on freed pages. */
        if(res == PROC_LOAD_IMG_FATAL)
            proc_exit(ctx, cproc, -1);
        return;
    }

    memcpy(ctx, &cproc->ctx, sizeof(context_t));
}

static int32_t sys_proc_set_uid(int32_t uid) {
    proc_t* cproc = get_current_proc();
    proc_t* owner = proc_get_proc(cproc);
    /* a negative uid marks a kernel-reserved task (see sys_signal) */
    if(owner == NULL || uid < 0 || !proc_cap_has(cproc, CAP_ROOT, 0))
        return -1;
    /* identity belongs to the process: the caps are dropped on the owner
       below, so its uid must change with them even when a thread calls */
    owner->info.uid = uid;
    cproc->info.uid = uid;
    /* becoming a real user revokes every capability on the owner proc */
    proc_cap_on_setuid(owner, uid);
    return 0;
}

static int32_t sys_proc_set_gid(int32_t gid) {
    proc_t* cproc = get_current_proc();
    proc_t* owner = proc_get_proc(cproc);
    if(owner == NULL || !proc_cap_has(cproc, CAP_ROOT, 0))
        return -1;
    owner->info.gid = gid;
    cproc->info.gid = gid;
    return 0;
}

static int32_t sys_proc_get_cmd(int32_t pid, char* cmd, int32_t sz) {
    if(sz <= 0)
        return -1;
    /* nothing longer than a cmd line is ever copied out */
    if(sz > PROC_INFO_MAX_CMD_LEN)
        sz = PROC_INFO_MAX_CMD_LEN;
    /* cmd is a user buffer of sz bytes that the kernel writes into */
    if(!user_write_ok(get_current_proc(), (ewokos_addr_t)cmd, (ewokos_addr_t)sz))
        return -1;
    return proc_get_cmd_safe(pid, cmd, sz);
}

static int32_t	sys_get_sys_info(sys_info_t* info, ewokos_addr_t size) {
    /*
     * Legacy ABI: before the size argument existed, callers used
     * syscall1(SYS_GET_SYS_INFO, &info), which passes 0 in arg1. Treat 0 as
     * "the kernel's own sys_info_t" so binaries built against the old header
     * (and machine BSPs still using the raw syscall) keep working.
     *
     * A non-zero size is the caller's own buffer size: the kernel writes
     * min(caller, kernel) and leaves the rest of the caller's buffer alone, so
     * a caller that only needs the leading fields - or was built against an
     * older, smaller layout - is served instead of rejected. sys_info_t itself
     * is a fixed SYS_INFO_SIZE (see sysinfo.h), so the field offsets a caller
     * reads never move with the board's core cap.
     */
    if(info == NULL)
        return -1;
    if(size == 0)
        size = sizeof(sys_info_t);
    ewokos_addr_t n = (size < sizeof(sys_info_t)) ? size : sizeof(sys_info_t);
    if(!user_write_ok(get_current_proc(), (ewokos_addr_t)info, n))
        return -1;
    memcpy(info, &_sys_info, n);

    /* Refreshed after the copy - only the fields the caller actually asked for. */
    if(n >= offsetof(sys_info_t, max_task_num) + sizeof(uint32_t))
        info->max_task_num = _kernel_config.max_task_num;
    if(n >= offsetof(sys_info_t, core_kernels) + sizeof(uint32_t) * SYS_INFO_MAX_CORES) {
        uint32_t cores = _sys_info.cores;
        if(cores > SYS_INFO_MAX_CORES)
            cores = SYS_INFO_MAX_CORES;
        proc_get_core_runtime_stats(info->core_procs, info->core_idles, info->core_kernels, cores);
    }
    return 0;
}

static int32_t	sys_get_sys_state(sys_state_t* info) {
    if(info == NULL)
        return -1;
    if(!user_write_ok(get_current_proc(), (ewokos_addr_t)info, sizeof(sys_state_t)))
        return -1;

    info->mem.free = get_free_mem_size();
    info->mem.kfree = kmalloc_free_size();
    info->mem.shared = shm_alloced_size();
    info->dma_used = dma_alloced_size();
    info->free_1k = get_free_1k_size();
    info->allocable_ram = get_allocable_ram_size();
    ewokos_addr_t kc_base, kc_top;
    arch_kernel_core_range(&kc_base, &kc_top);
    info->kernel_ram = (kc_top > kc_base) ? (kc_top - kc_base) : 0;
    info->kernel_usec = _kernel_info.uptime_usec;
    uint32_t cores = _sys_info.cores;
    if(cores > SYS_INFO_MAX_CORES)
        cores = SYS_INFO_MAX_CORES;
    proc_get_core_irq_usec(info->core_irqs, cores);
    svc_stat_lock();
    info->svc_total = _svc_total;
    memcpy(info->svc_counter, _svc_counter, SYS_CALL_NUM*4);
    svc_stat_unlock();
    return 0;
}

static vsyscall_info_t* sys_get_vsyscall_info(void) {
    return _kernel_info.vsyscall_info;
}

/* BKL observability snapshot. Runs on the kernel_lock slow path (it writes
 * user memory, so it must never join the query fastpath); the copy happens
 * under the lock, which is also what makes the plain counters consistent. */
static int32_t sys_klock_stats(klock_stats_t* stats, ewokos_addr_t size, int reset) {
    if(stats == NULL || size < sizeof(klock_stats_t))
        return -1;
    if(!user_write_ok(get_current_proc(), (ewokos_addr_t)stats, sizeof(klock_stats_t)))
        return -1;
#ifdef KERNEL_SMP
    kernel_lock_stats(stats, reset);
#else
    memset(stats, 0, sizeof(klock_stats_t));
#endif
    return 0;
}

static int32_t sys_shm_get(int32_t id, uint32_t size, int32_t flag) {
    return (int32_t)shm_get(id, size, flag);
}

static void* sys_shm_map(int32_t id) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL)
        return NULL;
    return shm_proc_map(cproc, id);
}

static int32_t sys_shm_unmap(void* p) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    return shm_proc_unmap(cproc, p);
}

static int32_t sys_shm_ctrl(int32_t id, int32_t cmd) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    /* access to the segment (and CAP_DMA for the pin hold) is checked there */
    return shm_proc_ctrl(cproc, id, cmd);
}

/* SYS_PROC_SHM_MAP_CAP: attach via a CAP_SHM slot. The slot itself is the
   authority proof (CAP_R required, CAP_W selects a writable view); the
   segment uuid pinned in the cap is revalidated against the live segment
   inside shm_proc_map_cap. */
static void* sys_shm_map_cap(int32_t slot) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL || slot < 0 || slot >= CNODE_SLOTS)
        return NULL;
    const cap_t* c = &cproc->cnode.slots[slot];
    if(c->type != CAP_SHM || (c->rights & CAP_R) == 0)
        return NULL;
    return shm_proc_map_cap(cproc, c->obj.shm.id, c->obj.shm.uuid, c->rights);
}
        
#define CACHE_OP_MAX_SIZE     (16u << 20)

static ewokos_addr_t sys_cache_op(ewokos_addr_t vaddr, uint32_t size, uint32_t op) {
    if(size == 0 || size > CACHE_OP_MAX_SIZE || op > ARCH_CACHE_OP_CLEAN_INVAL)
        return -1;
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || cproc->space == NULL)
        return -1;

    ewokos_addr_t lin_pa;
    if(dma_linear_range(vaddr, size, &lin_pa)) {
        ewokos_addr_t page = vaddr & ~(ewokos_addr_t)(PAGE_SIZE - 1u);
        ewokos_addr_t pa = resolve_phy_address(cproc->space->vm, page);
        if(pa == 0)
            return -1;
        if(pa == (lin_pa & ~(ewokos_addr_t)(PAGE_SIZE - 1u))) {
            if(arch_cache_op((const void*)P2V(lin_pa), size, op) != 0)
                return -1;
            return 0;
        }
    }

    uint32_t off = 0;
    while(off < size) {
        ewokos_addr_t va = vaddr + off;
        ewokos_addr_t page = va & ~(ewokos_addr_t)(PAGE_SIZE - 1u);
        ewokos_addr_t pa = resolve_phy_address(cproc->space->vm, page);
        if(pa == 0)
            return -1;
        uint32_t chunk = PAGE_SIZE - (uint32_t)(va - page);
        if(chunk > size - off)
            chunk = size - off;
        /* arch_cache_op ends in a full system barrier, so paying it per page
           dominates the line loop for big ranges.  DMA buffers are physically
           contiguous: coalesce them into one call per contiguous run. */
        uint32_t run = chunk;
        ewokos_addr_t next_pa = pa + chunk;
        while(off + run < size) {
            ewokos_addr_t nva = vaddr + off + run;
            ewokos_addr_t npage = nva & ~(ewokos_addr_t)(PAGE_SIZE - 1u);
            ewokos_addr_t npa = resolve_phy_address(cproc->space->vm, npage);
            if(npa == 0)
                return -1;
            if(npa != next_pa)
                break;
            uint32_t add = PAGE_SIZE - (uint32_t)(nva - npage);
            if(add > size - off - run)
                add = size - off - run;
            run += add;
            next_pa += add;
        }
        /* operate through the direct-map alias so the user mapping's
           attributes are irrelevant to the cache operation itself */
        if(arch_cache_op((const void*)P2V(pa + (va - page)), run, op) != 0)
            return -1;
        off += run;
    }
    return 0;
}

static ewokos_addr_t sys_dma_alloc_attr(uint32_t size, uint32_t attr) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || size == 0 || !proc_cap_has(cproc, CAP_DMA, CAP_W))
        return 0;

    ewokos_addr_t paddr = dma_alloc(cproc->info.pid, size);
    if(paddr == 0)
        return 0;
    ewokos_addr_t vaddr = dma_v_addr(paddr);
    /* dma_alloc rounded the run up to whole pages; map (and on failure
       unmap) exactly what it tracks */
    uint32_t msize = dma_size(cproc->info.pid, paddr);
    /* A cached DMA allocation keeps its kernel direct-map alias write-back
       too, otherwise sys_cache_op() through the alias (CLEAN/INVAL) would
       operate on a non-cacheable mapping and leave the WRBACK user lines
       stale or dirty. */
    if(attr == PTE_ATTR_WRBACK && msize != 0)
        dma_pages_set_attr(paddr, msize / PAGE_SIZE, PTE_ATTR_WRBACK);
    if(vaddr == 0 || msize == 0 ||
            map_pages_size(cproc->space->vm, vaddr, paddr, msize, AP_RW_RW, attr) != 0) {
        /* page-table OOM part way through: never hand out a half-mapped
           buffer, and give the physical run back */
        if(vaddr != 0 && msize != 0)
            unmap_pages(cproc->space->vm, vaddr, msize/PAGE_SIZE);
        /* same contract as sys_dma_free(): every core's TLB must drop the
           half-mapped window BEFORE the run re-enters the free list */
        flush_tlb();
        dma_free(cproc->info.pid, paddr);
        return 0;
    }
    flush_tlb();
    return vaddr;
}

static ewokos_addr_t sys_dma_alloc(uint32_t size) {
    return sys_dma_alloc_attr(size, PTE_ATTR_SYS_DMA);
}

static ewokos_addr_t sys_dma_alloc_cached(uint32_t size) {
    return sys_dma_alloc_attr(size, PTE_ATTR_WRBACK);
}

static int32_t sys_dma_free(ewokos_addr_t vaddr) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || !proc_cap_has(cproc, CAP_DMA, CAP_W))
        return -1;

    ewokos_addr_t paddr = dma_phy_addr(vaddr);
    if(paddr == 0)
        return -1;
    /* size 0: not a run this process owns - nothing to free or unmap */
    uint32_t size = dma_size(cproc->info.pid, paddr);
    if(size == 0)
        return -1;
    /* Revoke the caller's writable DMA-window mapping and invalidate every
     * core's TLB BEFORE the run returns to the page allocator. dma_free()
     * hands the pages straight back to kalloc (free-list node written into
     * the page head); a page must never re-enter the free list while a
     * writable alias - or a stale TLB entry on another core running a thread
     * of this proc - still resolves to it, or a concurrent user store
     * overwrites that node and the next kalloc_contig() unlink faults on a
     * garbage prev pointer. Mirrors sys_free_phy_contig()/shm_phys_free(). */
    unmap_pages(cproc->space->vm, vaddr, size/PAGE_SIZE);
    flush_tlb();
    dma_free(cproc->info.pid, paddr);
    return 0;
}

static ewokos_addr_t sys_dma_phy(ewokos_addr_t vaddr) {
    return dma_phy_addr(vaddr);
}

/* Raw physically-contiguous runs handed out by SYS_ALLOC_PHY_CONTIG. The page
 * allocator marks a run busy but records no length, and adjacent runs make a
 * forward bitmap scan ambiguous, so free-by-physical-base needs its own
 * base->size registry. Mirrors the DMA node list (mm/dma.c); nodes live in the
 * kernel heap. All access runs under the kernel lock (svc path). */
typedef struct st_phy_contig {
    ewokos_addr_t base;
    uint32_t size;
    int32_t pid;
    struct st_phy_contig* next;
    struct st_phy_contig* prev;
} phy_contig_t;
static phy_contig_t* _phy_contig_head = NULL;

/* O(1) lookup for compaction: one bitmap bit per allocable 16K page marking
 * raw SYS_ALLOC_PHY_CONTIG ownership, instead of walking the node list for
 * every validated candidate page. */
static uint8_t* _phy_contig_pages = NULL;
static ewokos_addr_t _phy_contig_pages_base = 0;
static uint32_t _phy_contig_pages_max = 0;

static void phy_contig_bitmap_init(void) {
    if(_phy_contig_pages != NULL)
        return;
    ewokos_addr_t base = _sys_info.allocable_phy_mem_base;
    ewokos_addr_t top = _sys_info.allocable_phy_mem_top;
    if(top <= base)
        return;
    uint32_t max = (uint32_t)((top - base) / PAGE_SIZE);
    uint32_t bytes = (max + 7u) / 8u;
    uint8_t* bm = (uint8_t*)kmalloc(bytes);
    if(bm == NULL)
        return;
    memset(bm, 0, bytes);
    _phy_contig_pages_base = base;
    _phy_contig_pages_max = max;
    _phy_contig_pages = bm;
}

static void phy_contig_bitmap_mark(ewokos_addr_t pa, uint32_t size, int on) {
    if(_phy_contig_pages == NULL || pa < _phy_contig_pages_base)
        return;
    uint64_t start = (pa - _phy_contig_pages_base) / PAGE_SIZE;
    uint64_t pages = (size + PAGE_SIZE - 1) / PAGE_SIZE;
    for(uint64_t i = start; i < start + pages && i < _phy_contig_pages_max; i++) {
        uint32_t idx = (uint32_t)i;
        if(on)
            _phy_contig_pages[idx >> 3] |= (uint8_t)(1u << (idx & 7));
        else
            _phy_contig_pages[idx >> 3] &= (uint8_t)~(1u << (idx & 7));
    }
}

/* Claim a physically-contiguous run inside [phy_base, phy_base + phy_size)
 * (phy_size == 0 = open upper end) and return its physical base, or 0. Same
 * contiguous-physical primitive dma_alloc uses, but with a caller-specified
 * range and no DMA-node tracking / user mapping: the caller owns the run and
 * releases it with SYS_FREE_PHY_CONTIG (or it is reclaimed on process exit). */
static ewokos_addr_t sys_alloc_phy_contig(uint32_t size, ewokos_addr_t phy_base,
        ewokos_addr_t phy_size) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || size == 0 || !proc_cap_has(cproc, CAP_DMA, CAP_W))
        return 0;
    ewokos_addr_t base = mm_alloc_contig(size, phy_base, phy_size, 1);
    if(base == 0)
        return 0;
    dma_pages_set_attr(base, ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE,
            PTE_ATTR_SYS_DMA);

    /* Record the extent and owner so SYS_FREE_PHY_CONTIG can recover the run
     * from the base alone and proc_funeral can reclaim it on exit. If the
     * registry node cannot be allocated, hand the run straight back rather
     * than leaking an untrackable allocation. */
    phy_contig_t* n = (phy_contig_t*)kcalloc(1, sizeof(phy_contig_t));
    if(n == NULL) {
        dma_pages_set_attr(base, ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE,
                PTE_ATTR_WRBACK);
        kfree_contig((void*)P2V(base), ALIGN_UP(size, PAGE_SIZE) / PAGE_SIZE);
        return 0;
    }
    n->base = base;
    n->size = ALIGN_UP(size, PAGE_SIZE);
    n->pid = cproc->info.pid;
    n->next = _phy_contig_head;
    if(_phy_contig_head != NULL)
        _phy_contig_head->prev = n;
    _phy_contig_head = n;
    phy_contig_bitmap_init();
    phy_contig_bitmap_mark(n->base, n->size, 1);
    return base;
}

/* Release a run claimed by SYS_ALLOC_PHY_CONTIG by its physical base. Returns
 * 0 on success, -1 if the base is unknown, the caller lacks CAP_DMA, or a
 * block mapping still covers the run (cannot be revoked page-exactly). */
static int32_t sys_free_phy_contig(ewokos_addr_t phy_base) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || !proc_cap_has(cproc, CAP_DMA, CAP_W))
        return -1;
    for(phy_contig_t* n = _phy_contig_head; n != NULL; n = n->next) {
        if(n->base != phy_base)
            continue;
        /* Only the owner may release a run: the revoke below covers the
         * caller's page tables alone, so freeing someone else's run would
         * leave its owner mapping pages the allocator hands out again. */
        if(n->pid != cproc->info.pid)
            return -1;
        /* Revoke any user mapping the caller built over the run (e.g. via
         * SYS_MEM_MAP_NOCACHE) BEFORE the pages return to the allocator, so no stale
         * PTE can resolve to a recycled page. -1 means a block descriptor
         * covers the run and cannot be split here: refuse the free. */
        int32_t revoked = arch_unmap_ptes_phy(cproc->space->vm, n->base, n->size);
        if(revoked < 0)
            return -1;
        if(revoked > 0)
            flush_tlb();
        phy_contig_bitmap_mark(n->base, n->size, 0);
        dma_pages_set_attr(n->base, n->size / PAGE_SIZE, PTE_ATTR_WRBACK);
        kfree_contig((void*)P2V(n->base), n->size / PAGE_SIZE);
        if(n->prev != NULL)
            n->prev->next = n->next;
        else
            _phy_contig_head = n->next;
        if(n->next != NULL)
            n->next->prev = n->prev;
        kfree(n);
        return 0;
    }
    return -1;
}

int32_t phy_contig_page_movable(ewokos_addr_t paddr) {
    if(_phy_contig_pages != NULL) {
        if(paddr < _phy_contig_pages_base)
            return 1;
        uint64_t idx = (paddr - _phy_contig_pages_base) / PAGE_SIZE;
        if(idx >= _phy_contig_pages_max)
            return 1;
        return ((_phy_contig_pages[idx >> 3] >> (idx & 7)) & 1u) ? 0 : 1;
    }
    for(phy_contig_t* n = _phy_contig_head; n != NULL; n = n->next) {
        if(paddr >= n->base && paddr < n->base + n->size)
            return 0;
    }
    return 1;
}

/* Reclaim every raw contig run owned by a dying process (proc_funeral,
 * TASK_TYPE_PROC branch). The process's page tables are torn down by
 * free_page_tables() right after, so its user mappings of these runs die with
 * the space - only the physical runs and registry nodes need explicit release
 * here, mirroring dma_release()/shm_release_orphans(). Kernel lock held. */
void phy_contig_release_owner(int32_t pid) {
    phy_contig_t* n = _phy_contig_head;
    while(n != NULL) {
        phy_contig_t* next = n->next;
        if(n->pid == pid) {
            phy_contig_bitmap_mark(n->base, n->size, 0);
            dma_pages_set_attr(n->base, n->size / PAGE_SIZE, PTE_ATTR_WRBACK);
            kfree_contig((void*)P2V(n->base), n->size / PAGE_SIZE);
            if(n->prev != NULL)
                n->prev->next = n->next;
            else
                _phy_contig_head = n->next;
            if(n->next != NULL)
                n->next->prev = n->prev;
            kfree(n);
        }
        n = next;
    }
}

static ewokos_addr_t sys_shm_phy(int32_t shm_id, ewokos_addr_t vaddr) {
    return shm_phy_addr(shm_id, vaddr);
}

static ewokos_addr_t sys_mem_map(ewokos_addr_t vaddr, ewokos_addr_t paddr, uint32_t size, uint32_t attr) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(cproc == NULL || size == 0)
        return 0;

    /*
     * Constrain the caller-chosen virtual target. sys_mem_map legitimately
     * maps device memory into the kernel-half device windows (MMIO at
     * _sys_info.mmio.v_base, and DMA/framebuffer above it), which sit FAR above
     * the kernel's own image - so the target must NOT be restricted to user VA.
     * What it must never do is overlap the kernel's private core: the image,
     * vsyscall page, page directories, allocable dirs, kmalloc bootstrap,
     * the allocable direct map and the kmalloc window above it, all inside
     * [KERNEL_BASE, KMALLOC_END). Remapping over those would
     * let a CAP_FRAME holder rewrite kernel text or page tables. The
     * device windows and any user VA both fall outside that range and pass.
     */
    {
        if(size > UINT32_MAX - (PAGE_SIZE - 1u))
            return 0;
        uint32_t rounded = ALIGN_UP(size, PAGE_SIZE);
        if(paddr > (ewokos_addr_t)-1 - rounded)
            return 0;
        uint64_t span = ALIGN_UP((uint64_t)rounded + (paddr & (PAGE_SIZE - 1u)), PAGE_SIZE);
        ewokos_addr_t start = ALIGN_DOWN(vaddr, PAGE_SIZE);
        if(span > (ewokos_addr_t)-1 - start)
            return 0;
        ewokos_addr_t mend = start + (ewokos_addr_t)span;
        if(start < KMALLOC_END && mend > KERNEL_BASE)
            return 0; /* range overlaps the kernel core */
        if(!platform_user_mem_window_ok(start, (ewokos_addr_t)span))
            return 0;
    }

    /* The only gate is the capability check: a covering CAP_FRAME cap with
       CAP_W (CAP_ROOT bypasses, keeping every root driver working). */
    if(!proc_cap_check_frame(cproc, paddr, size, CAP_W))
        return 0;
    size = ALIGN_UP(size, PAGE_SIZE);

    /*
     * attr is chosen by the caller:
     *   PTE_ATTR_DEV        - MMIO / reserved carveouts (nGnRnE outer-shareable
     *                         on aarch64): strict ordering for register or
     *                         firmware-owned regions.
     *   PTE_ATTR_NOCACHE    - RAM (dma buffers): Normal Non-Cacheable, writes
     *                         bypass cache so the device sees them in DRAM.
     *   PTE_ATTR_FRAMEBUFFER- linear scan-out: write-combining on x86, so a
     *                         full-frame repaint is burst writes instead of one
     *                         uncached store per pixel. Falls back to
     *                         PTE_ATTR_DEV on architectures that do not define
     *                         it.
     */
    if(map_pages_size(cproc->space->vm, vaddr, paddr, size, AP_RW_RW, attr) != 0) {
        /* page-table OOM part way through: drop the partial mapping rather
           than report success for a range that faults half way in */
        unmap_pages(cproc->space->vm, ALIGN_DOWN(vaddr, PAGE_SIZE), size / PAGE_SIZE);
        flush_tlb();
        return 0;
    }
    flush_tlb();
    return vaddr;
}

/*
 * SYS_MEM_MAP_NOCACHE deliberately has no kernel-side allocation object: device and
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
    if(!platform_user_mem_window_ok(start, end - start))
        return -1;

    /*
     * Tearing a mapping down takes the same authority as building it. The
     * kernel-half device windows are reached through tables every process
     * shares with the kernel, so an ungated unmap let any process pull the
     * kernel's own MMIO (uart, interrupt controller) out from under it; in
     * the user half it dropped heap/stack/shm PTEs behind the refcounts.
     * CAP_ROOT keeps every root driver working; anyone else needs a
     * CAP_FRAME cap over the frame behind each page it wants removed.
     */
    if(!proc_cap_has(cproc, CAP_ROOT, 0)) {
        for(ewokos_addr_t v = start; v != end; v += PAGE_SIZE) {
            if(arch_user_page_access(cproc->space->vm, v) < 0)
                continue; /* nothing mapped here */
            if(!proc_cap_check_frame(cproc,
                    resolve_phy_address(cproc->space->vm, v), PAGE_SIZE, CAP_W))
                return -1;
        }
    }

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

static int32_t sys_proc_priority(int32_t pid, uint32_t priority) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_check_proc(cproc, pid, CAP_W))
        return -1;

    proc_t* proc = proc_get(pid);
    if(proc == NULL)
        return -1;
    proc->info.priority = priority;
    return 0;
}

static int32_t sys_proc_ready_ping(void) {
    /* NULL when the caller is a thread whose owner proc already died */
    proc_t* proc = proc_get_proc(get_current_proc());
    if(proc == NULL || proc->space == NULL)
        return -1;
    proc->space->ready_ping = true;
    return 0;
}

static void sys_get_kevent(context_t* ctx, kevent_t* kev) {
    ctx->gpr[0] = -1;
    /* kev is a user buffer the kernel writes an event into */
    if(!user_write_ok(get_current_proc(), (ewokos_addr_t)kev, sizeof(kevent_t)))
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
    /* written before any switch: ctx is the next task's frame afterwards */
    ctx->gpr[0] = 0;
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
    ctx->gpr[0] = 0;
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

static int32_t sys_proc_wakeup(int32_t pid, ewokos_addr_t token) {
    proc_t* cproc = get_current_proc();
    proc_t* proc = proc_get(pid);
    /* an invalid/dead pid is an error for every caller, root included */
    if(proc == NULL)
        return -1;
    /*
     * Non-root may only wake a same-uid peer (same rule as sys_signal):
     * the shm-pipe data plane relies on reader/writer waking each other
     * directly with proc_wakeup_by(), and both ends of a pipe normally
     * run as the same user. Cross-user wakes stay root-only.
     */
    if(cproc->info.uid > 0 && cproc->info.uid != proc->info.uid) {
        /* CAP_PROCESS/CAP_W on the target overrides the same-uid rule */
        if(!proc_cap_check_proc(cproc, pid, CAP_W))
            return -1;
    }
    proc_wakeup_by(proc, token);
    return 0;
}

static int32_t sys_core_proc_ready(void) {
    proc_t* cproc = get_current_proc();
    if(!proc_cap_has(cproc, CAP_ROOT, 0))
        return -1;
    _core_proc_ready = true;
    proc_set_core_pid_safe(cproc->info.pid);
    return 0;
}

static int32_t sys_core_proc_pid(void) {
    return proc_get_core_pid_safe();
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
    proc_t* proc = proc_get_proc(get_current_proc());
    /* -2: not permitted. libc only retries on -1, so this ends its loop. */
    if(proc == NULL || !proc_cap_has(proc, CAP_IRQ, CAP_X)) {
        ctx->gpr[0] = -2;
        return;
    }
    /* a successful send may switch to the target, after which ctx is not
       this caller's frame: the result goes in first, a refusal (which never
       switches) overwrites it. -1 is what libc retries on. */
    ctx->gpr[0] = 0;
    if(interrupt_soft_send(ctx, to_pid, entry, data) != 0)
        ctx->gpr[0] = -1;
}

static inline void sys_mmio_rw(ewokos_addr_t arg0, uint32_t arg1, uint32_t arg2, context_t* ctx){
    volatile uint32_t *reg = (volatile uint32_t *)arg0;
    uint32_t val = arg1;
    uint32_t mask = arg2;
    ewokos_addr_t base = _sys_info.mmio.v_base;
    ewokos_addr_t size = _sys_info.mmio.size;

    /* The result is the register value, so there is no out-of-band error
       code: every refusal reads back as 0. The whole 32-bit register must
       lie inside the mmio window and be word aligned - the range test and
       the v->p conversion below use the same base. */
    ctx->gpr[0] = 0;
    if((arg0 & (sizeof(uint32_t) - 1)) != 0 ||
            size < sizeof(uint32_t) ||
            arg0 < base || (arg0 - base) > (size - sizeof(uint32_t)))
        return;

    /* kernel-mediated mmio writes need CAP_FRAME/CAP_W on the backing
       physical range; previously any user proc could poke any register */
    ewokos_addr_t paddr = arg0 - base + _sys_info.mmio.phy_base;
    if(!proc_cap_check_frame(get_current_proc(), paddr, sizeof(uint32_t), CAP_W))
        return;
    *reg &= ~(mask);
    *reg |= (val & mask);
    ctx->gpr[0] = *reg;
}

/*
 * SYS_CACHE_SYNC: publish user-written bytes to the instruction-fetch path.
 *
 * boot.S leaves SCTLR_EL1.UCI clear, so EL0 cannot execute DC CIVAC / IC IVAU
 * at all - the attempt traps. A dynamic loader (dlopen) or a JIT that has just
 * written machine code therefore has no way to make it executable on its own.
 * The kernel already performs exactly this sequence when it installs a new
 * process image (see proc_load_segment / proc_load_image in proc.c: clean each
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
#define SYS_CACHE_SYNC_MAX (64*MB)

static int32_t sys_cache_sync(ewokos_addr_t vaddr, uint32_t size) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL)
        return -1;
    if(size == 0)
        return 0;
    /* the walk below runs with irqs off under the kernel lock: bound it */
    if(size > SYS_CACHE_SYNC_MAX)
        return -1;
    /* never let a caller steer the clean over kernel VA (see user_ptr_ok) */
    if(!user_ptr_ok(cproc, vaddr, size))
        return -1;

    ewokos_addr_t cur = vaddr;
    ewokos_addr_t stop = vaddr + size;
    while(cur < stop) {
        uint32_t chunk = (uint32_t)(PAGE_SIZE - (cur & (PAGE_SIZE - 1)));
        if((ewokos_addr_t)chunk > stop - cur)
            chunk = (uint32_t)(stop - cur);
        /* Only pages of managed RAM have a kernel alias in the direct map. A
           device/frame mapping set up by SYS_MEM_MAP resolves to a physical
           address whose P2V() is not mapped at all - cleaning through it
           would fault in kernel mode - and never holds code to publish. */
        ewokos_addr_t phy = resolve_phy_address(cproc->space->vm, cur);
        if(phy != 0 && phy >= _pages_ref.phy_base &&
                page_ref_index(phy) < _pages_ref.max)
            dcache_clean_code_range((const void*)P2V(phy), chunk);
        cur += chunk;
    }
    invalidate_icache_all();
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

/* One clock-gated WFI for the per-core idle proc (SYS_IDLE_WFI). The idle
 * loop in init used to spin at EL0 between IRQs, holding the core at full
 * frequency; waiting here keeps it clock-gated instead. Runs on the query
 * fastpath: WFI must never hold the kernel lock, or every other core's
 * syscall would spin behind a sleeping idle core until its next tick. The
 * current-proc read is lock-free-safe: only this core switches its own
 * current proc, and is_core_idle_proc is set at fork and never changes.
 * WFI wakes on a pending IRQ even with PSTATE.I masked, so the disable the
 * trap entry did cannot strand it; the IRQ is taken on the way back to EL0
 * and the idle-hook (PSCI park when powerd armed the gate) still runs at
 * its tail exactly as before. */
static int32_t sys_idle_wfi(void) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || !cproc->is_core_idle_proc)
        return -1;
#ifdef KERNEL_SMP
    __sync_synchronize();
    if(_cpu_cores[get_core_id()].need_resched != 0)
        return 0;
#endif
    wfi();
    return 0;
}

static inline void _svc_handler(int32_t code, ewokos_addr_t arg0, ewokos_addr_t arg1, ewokos_addr_t arg2, context_t* ctx) {
    switch(code) {
    default:
        /* unknown / reserved number: fail it. Without this the caller would
           get back whatever the trap frame held in gpr[0] on entry - the
           syscall number itself on aarch64 - which reads as success. */
        ctx->gpr[0] = (ewokos_addr_t)-1;
        return;
    case SYS_PLATFORM_CTL:
        ctx->gpr[0] = (ewokos_addr_t)-1;
        if(proc_cap_has(proc_get_proc(get_current_proc()), CAP_ROOT, 0))
            ctx->gpr[0] = platform_control_arch(arg0, arg1, arg2);
        return;
    case SYS_EXIT:
        sys_exit(ctx, arg0);
        return;
    case SYS_SIGNAL_SETUP:
        ctx->gpr[0] = sys_signal_setup(arg0);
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
        ctx->gpr[0] = sys_free(arg0);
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
    case SYS_EXEC_IMG:
        sys_exec_img(ctx, (const char*)arg0, (int32_t)arg1, (const exec_img_t*)arg2);
        return;
    case SYS_FORK:
        sys_fork(ctx);
        return;
    case SYS_DETACH:
        ctx->gpr[0] = sys_detach();
        return;
    case SYS_WAIT_PID:
        sys_waitpid(ctx, arg0);
        return;
    case SYS_YIELD: 
        ctx->gpr[0] = 0;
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
    case SYS_KLOCK_STATS:
        ctx->gpr[0] = sys_klock_stats((klock_stats_t*)arg0, arg1, (int32_t)arg2);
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
    case SYS_PROC_SHM_MAP_CAP:
        ctx->gpr[0] = (ewokos_addr_t)sys_shm_map_cap((int32_t)arg0);
        return;
    case SYS_SHM_PHY_ADDR:
        ctx->gpr[0] = sys_shm_phy(arg0, (ewokos_addr_t)arg1);
        return;
    case SYS_THREAD:
        sys_thread(ctx, arg0, arg1, arg2);
        return;
    case SYS_KPRINT:
        ctx->gpr[0] = sys_kprint((const char*)arg0, (uint32_t)arg1);
        return;
    case SYS_MEM_MAP:
        ctx->gpr[0] = sys_mem_map(arg0, arg1, (uint32_t)arg2, PTE_ATTR_DEV);
        return;
    case SYS_MEM_MAP_NOCACHE:
        ctx->gpr[0] = sys_mem_map(arg0, arg1, (uint32_t)arg2, PTE_ATTR_NOCACHE);
        return;
    case SYS_MEM_MAP_WC:
        ctx->gpr[0] = sys_mem_map(arg0, arg1, (uint32_t)arg2, PTE_ATTR_FRAMEBUFFER);
        return;
    case SYS_MEM_UNMAP:
        ctx->gpr[0] = sys_mem_unmap(arg0, (uint32_t)arg1);
        return;
    case SYS_DMA_ALLOC:
        ctx->gpr[0] = sys_dma_alloc((uint32_t)arg0);
        return;
    case SYS_DMA_ALLOC_CACHED:
        ctx->gpr[0] = sys_dma_alloc_cached((uint32_t)arg0);
        return;
    case SYS_DMA_FREE:
        ctx->gpr[0] = sys_dma_free(arg0);
        return;
    case SYS_DMA_PHY_ADDR:
        ctx->gpr[0] = sys_dma_phy(arg0);
        return;
    case SYS_ALLOC_PHY_CONTIG:
        ctx->gpr[0] = sys_alloc_phy_contig((uint32_t)arg0, arg1, arg2);
        return;
    case SYS_FREE_PHY_CONTIG:
        ctx->gpr[0] = (ewokos_addr_t)sys_free_phy_contig(arg0);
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
        ctx->gpr[0] = proc_ipc_set_return((uint32_t)arg0, (proto_t*)arg1);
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
        ctx->gpr[0] = sys_proc_ready_ping();
        return;
    case SYS_GET_KEVENT:
        sys_get_kevent(ctx, (kevent_t*)arg0);
        return;
    case SYS_WAKEUP:
        ctx->gpr[0] = sys_proc_wakeup((int32_t)arg0, arg1);
        return;
    case SYS_BLOCK:
        sys_proc_block(ctx, (uint32_t)arg0);
        return;
    case SYS_BLOCK_TIMEOUT:
        sys_proc_block_timeout(ctx, (uint32_t)arg0, (uint32_t)arg1);
        return;
    case SYS_CORE_READY:
        ctx->gpr[0] = sys_core_proc_ready();
        return;
    case SYS_CORE_PID:
        ctx->gpr[0] = sys_core_proc_pid();
        return;
    case SYS_IPC_DISABLE:
        ctx->gpr[0] = proc_ipc_disable();
        return;
    case SYS_IPC_ENABLE:
        ctx->gpr[0] = proc_ipc_enable();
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
        ctx->gpr[0] = semaphore_free(arg0);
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
        ctx->gpr[0] = sys_proc_priority(arg0, (uint32_t)arg1);
        return;
    case SYS_CACHE_SYNC:
        ctx->gpr[0] = sys_cache_sync(arg0, (uint32_t)arg1);
        return;
    case SYS_CACHE_OP:
        ctx->gpr[0] = sys_cache_op(arg0, (uint32_t)arg1, (uint32_t)arg2);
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
    case SYS_IDLE_WFI:
        ctx->gpr[0] = (ewokos_addr_t)sys_idle_wfi();
        return;
    case SYS_BIND_CORE:
        proc_bind_core(ctx, (int32_t)arg0);
        return;
    case SYS_TRACE:
        ctx->gpr[0] = (ewokos_addr_t)sys_trace((uint32_t)arg0,
                (uint64_t)arg1, (uint64_t)arg2);
        return;
    }
}

/* Every svc exit lands in user code: park point for an RCU expedited
 * rendezvous opened while this core was inside the kernel (the initiator
 * drops the kernel lock while waiting, so a core that acquired it must
 * ack here before eret), and a quiescent-state report. */
static inline void svc_return_to_user(void) {
    uint32_t cid = get_core_id();
    rcu_expedite_gate(cid);
    rcu_qs_report();
}

inline void svc_handler(int32_t code, ewokos_addr_t arg0, ewokos_addr_t arg1, ewokos_addr_t arg2, context_t* ctx) {
    __irq_disable();
    svc_account(code);
    if(svc_is_query_fastpath(code)) {
        _svc_handler(code, arg0, arg1, arg2, ctx);
        svc_return_to_user();
        return;
    }
    kernel_lock();
    /* Attribute this hold to the syscall for SYS_KLOCK_STATS (IRQ and abort
     * entries keep the SYS_CALL_NUM "other" tag). */
    kernel_lock_site((code >= 0 && code < SYS_CALL_NUM) ? (uint32_t)code : SYS_CALL_NUM);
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
    proc_t* cproc = get_current_proc();
    if(cproc == NULL) {
        schedule(ctx);
        kernel_unlock();
        svc_return_to_user();
        return;
    }
    /*
     * A handler frame its watchdog already gave up on: the scene to resume
     * is back in proc->ctx and proc_switch() drops this frame at the next
     * switch-out. It must not get another call in first - the reply slot and
     * the handler state it would act on belong to the restored flow again.
     * Fail the call and switch now.
     */
    if(cproc->info.type == TASK_TYPE_PROC && cproc->space != NULL &&
            (cproc->space->interrupt.restore_pending != 0 ||
             cproc->space->ipc_server.restore_pending != 0)) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        schedule(ctx);
        kernel_unlock();
        svc_return_to_user();
        return;
    }
    _svc_handler(code, arg0, arg1, arg2, ctx);
    kernel_unlock();
    svc_return_to_user();
}
