#include <kernel/posix_ipc.h>
#include <kernel/mailbox.h>
#include <kernel/mailbox_age.h>
#include <mm/ipc_buffer.h>
#include <kernel/system.h>
#include <kernel/proc.h>
#include <kernel/cap.h>
#include <kernel/kernel.h>
#include <kernel/schedule.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/kmalloc_vm.h>
#include <mm/dma.h>
#include <mm/shm.h>
#include <kernel/svc.h>
#include <kernel/kevqueue.h>
#include <kernel/semaphore.h>
#include <kstring.h>
#include <kprintf.h>
#include <queue.h>
#include <kernel/elf.h>
#include <kernel/hw_info.h>
#include <kernel/core.h>
#include <kernel/irq.h>
#include <kernel/fine_clock.h>
#include <dev/timer.h>
#include <stddef.h>
#include <signals.h>

#define ZOMBIE_TIMEOUT 3000000ULL

static proc_t **_task_table;//[_kernel_config.max_task_num];

/*
 * Address spaces are allocated on demand: each PROC's root table is its own
 * physically-contiguous run (kalloc_contig) claimed at creation and returned
 * at funeral - no boot-time pool reservation.
 *
 * The ASID (TLB tag) comes from this tiny fixed id bitmap instead of a pool
 * slot index. Only aarch64 acts on ASIDs; when the ids run out, asid 0 routes
 * the switch through the full local TLB-flush path (correct, just slower),
 * so there is no hard cap on live address spaces.
 */
#define ASID_SLOTS 128
static uint32_t _asid_used[ASID_SLOTS / 32];

static uint32_t asid_alloc(void) {
    for(uint32_t i = 0; i < ASID_SLOTS / 32; i++) {
        uint32_t free_bits = ~_asid_used[i];
        if(free_bits == 0)
            continue;
        for(uint32_t b = 0; b < 32; b++) {
            if(free_bits & (1u << b)) {
                _asid_used[i] |= 1u << b;
                return i * 32 + b + 1;
            }
        }
    }
    return 0;
}

static void asid_free(uint32_t asid) {
    if(asid == 0 || asid > ASID_SLOTS)
        return;
    _asid_used[(asid - 1) / 32] &= ~(1u << ((asid - 1) % 32));
}

/* Root-table run: the ARM32 16KB L1 must be physically contiguous AND
 * aligned to its own size for TTBR; kalloc_contig only guarantees page
 * alignment, so claim alignment-slack pages and align inside the run.
 * Other archs have PAGE_DIR_SIZE == PAGE_SIZE: one page suffices. */
static page_dir_entry_t* vm_root_alloc(ewokos_addr_t* run_out, uint32_t* pages_out) {
    uint32_t root_pages = ALIGN_UP(PAGE_DIR_SIZE, PAGE_SIZE) / PAGE_SIZE;
    uint32_t run_pages = root_pages;
    if(PAGE_DIR_SIZE > PAGE_SIZE)
        run_pages += PAGE_DIR_SIZE / PAGE_SIZE - 1;
    /* A single-page root is a page-table page: take it from the dedicated
     * pool so it never lands inside a contiguity-critical reserve range
     * (kalloc_contig scans from the bottom of RAM, reserves included).
     * ARM32's 16KB L1 needs a contiguous aligned run - keep kalloc_contig. */
    void* run;
    if(run_pages == 1)
        run = kalloc_page_table();
    else
        run = kalloc_contig(run_pages, 0, 0);
    if(run == NULL)
        return NULL;
    *run_out = (ewokos_addr_t)run;
    *pages_out = run_pages;
    return (page_dir_entry_t*)P2V(ALIGN_UP(V2P((ewokos_addr_t)run), PAGE_DIR_SIZE));
}

static void vm_root_free(ewokos_addr_t run, uint32_t pages) {
    if(run != 0) {
        if(pages == 1)
            kfree_page_table((void*)run);
        else
            kfree_contig((void*)run, pages);
    }
}

static queue_t _ready_queue[CPU_MAX_CORES];
/* A remote task owns exactly one ready_item. Task destruction, migration
 * and ordinary wakes unlink it from either queue using the same backlink. */
static queue_t _mail_inbox[CPU_MAX_CORES];
static void drain_mailbox_locked(unsigned core);
static queue_t _interrupt_timeout_queue;
static queue_t _ipc_timeout_queue;
static queue_t _priority_update_queue;

static int32_t _current_proc[CPU_MAX_CORES];
static uint32_t _use_core_id = 0;
static uint32_t _proc_uuid = 0;
static inline void proc_kick_ready_core(proc_t* proc);
static int32_t _last_create_pid = 0;
static uint64_t _run_window_start_usec = 0;
static void proc_wakeup_all_state(proc_t* proc);
static inline void proc_ready_with_order(proc_t* proc, bool push_head);
static inline void proc_queue_remove_all(proc_t* proc);

bool _core_proc_ready = false;
int32_t _core_proc_pid = -1;
uint32_t _ipc_uid = 0;

/*
 * Per-task user thread-local storage base.
 *
 * The cross toolchain is built single-threaded, so it lowers every
 * __thread / thread_local to libgcc's emulated TLS rather than to a native
 * TLS relocation, and libc backs that emulation with one block per task hung
 * off the user thread register (see libewoksys src/tls/emutls.c). The register
 * is free for that use: nothing else in the kernel reads or writes it, and it
 * is not part of context_t, so the switch has to carry it explicitly.
 *
 * On architectures without such a register the field stays 0 and libc falls
 * back to whatever the toolchain provides.
 *
 * These are arch hooks (declared in <kernel/proc.h>): the weak defaults below
 * keep platforms without a user thread register building unchanged, and
 * aarch64 provides strong overrides in
 * kernel/platform/aarch64/arch/common/src/proc_arch.c.
 */
__attribute__((weak)) ewokos_addr_t arch_proc_tls_base_read(void) {
	return 0;
}

__attribute__((weak)) void arch_proc_tls_base_write(ewokos_addr_t v) {
	(void)v;
}

__attribute__((weak)) void arch_proc_thread_tls_reset(context_t* ctx) {
	(void)ctx;
}

__attribute__((weak)) bool arch_proc_heap_shrink_enabled(void) {
	return true;
}

__attribute__((weak)) bool arch_proc_heap_release_enabled(void) {
	return true;
}

__attribute__((weak)) void arch_proc_idle_init(proc_t* proc) {
	(void)proc;
}

__attribute__((weak)) void arch_mark_pte_noexec(page_dir_entry_t* vm, ewokos_addr_t vaddr) {
	(void)vm;
	(void)vaddr;
}

__attribute__((weak)) void arch_mark_stack_pte_noexec(page_dir_entry_t* vm, ewokos_addr_t vaddr) {
	(void)vm;
	(void)vaddr;
}

/*
 * Only reachable from dl_window_clone(), whose body compiles to nothing on a
 * target with no anonymous-mapping window - i.e. exactly the targets that fall
 * back to this default. Fail rather than report success: a "mapped" page that
 * is not in the page tables would leave the child faulting on an address the
 * parent had valid, so the caller frees the page and unwinds instead.
 */
__attribute__((weak)) int32_t arch_clone_pte_prot(page_dir_entry_t* to_vm,
		ewokos_addr_t vaddr, void* page, page_dir_entry_t* from_vm) {
	(void)to_vm;
	(void)vaddr;
	(void)page;
	(void)from_vm;
	return -1;
}

#ifdef KERNEL_SMP
static int32_t _proc_spin = 0;
static int32_t _proc_lock_owner = -1;
static uint32_t _proc_lock_depth = 0;
#endif

static inline uint64_t proc_account_now_usec(void) {
    return irq_accounting_now_usec();
}

void proc_lock_enter(void) {
#ifdef KERNEL_SMP
    int32_t core = (int32_t)get_core_id();
    if(_proc_lock_owner == core) {
        _proc_lock_depth++;
        return;
    }
    mcore_lock(&_proc_spin);
    _proc_lock_owner = core;
    _proc_lock_depth = 1;
#endif
}

void proc_lock_leave(void) {
#ifdef KERNEL_SMP
    if(_proc_lock_owner != (int32_t)get_core_id() || _proc_lock_depth == 0)
        return;
    _proc_lock_depth--;
    if(_proc_lock_depth == 0) {
        _proc_lock_owner = -1;
        mcore_unlock(&_proc_spin);
    }
#endif
}

static inline void proc_account_running_until(proc_t* proc, uint64_t now_usec) {
    if(proc == NULL || !proc->run_accounting_active)
        return;
    if(get_current_core_proc(proc->info.core) != proc)
        return;
    if(now_usec > proc->run_last_start_usec) {
        uint64_t elapsed = now_usec - proc->run_last_start_usec;
        proc->run_usec_counter += elapsed;
    }
    uint64_t ticks = mailbox_clock();
    if(!proc->mb_lock_wait && ticks > proc->mb_start_ticks)
        proc->mb_cpu_ticks += ticks - proc->mb_start_ticks;
    proc->mb_start_ticks = ticks;
    proc->run_last_start_usec = now_usec;
}

/* A service cannot make progress while contending for the global SVC
 * lock. Keep ordinary utilization accounting live, but freeze its donation
 * clock, including snapshots taken by the boot CPU during the wait. */
void proc_budget_lock_wait(bool waiting) {
    proc_lock_enter();
    proc_t* p = get_current_proc();
    if(p) {
        proc_account_running_until(p, proc_account_now_usec());
        p->mb_lock_wait = waiting;
    }
    proc_lock_leave();
}

/* Unlike the utilization window this counter never resets at a tick. */
uint64_t proc_mailbox_runtime(proc_t* p) {
    proc_lock_enter();
    uint64_t now = mailbox_clock();
    uint64_t total = p->mb_cpu_ticks;
    if(!p->mb_lock_wait && p->run_accounting_active && now > p->mb_start_ticks)
        total += now - p->mb_start_ticks;
    proc_lock_leave();
    return total;
}

static inline void proc_account_switch_out(proc_t* proc, uint64_t now_usec) {
    proc_account_running_until(proc, now_usec);
    if(proc != NULL)
        proc->run_accounting_active = false;
}

static inline void proc_account_switch_in(proc_t* proc, uint64_t now_usec) {
    if(proc == NULL)
        return;
    proc->run_last_start_usec = now_usec;
    proc->mb_start_ticks = mailbox_clock();
    proc->run_accounting_active = true;
}

static inline uint32_t proc_run_usec_snapshot_at(proc_t* proc, uint64_t now_usec) {
    uint64_t average;
    uint64_t window_usec;

    if (proc == NULL)
        return 0;

    if(now_usec <= _run_window_start_usec)
        return 0;

    window_usec = now_usec - _run_window_start_usec;
    average = (proc->run_usec_counter * 1000000ULL) / window_usec;
    if (average > 0xffffffffULL)
        average = 0xffffffffULL;
    return (uint32_t)average;
}

static void proc_refresh_runtime_stats_internal(bool refresh_idle, bool refresh_non_idle, uint64_t now_usec) {
    for (uint32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* proc = _task_table[i];
        if (proc == NULL || proc->info.state == UNUSED || proc->info.state == ZOMBIE)
            continue;
        if(proc->is_core_idle_proc && !refresh_idle)
            continue;
        if(!proc->is_core_idle_proc && !refresh_non_idle)
            continue;
        proc_account_running_until(proc, now_usec);
        proc->info.run_usec = proc_run_usec_snapshot_at(proc, now_usec);
    }
}

void proc_refresh_runtime_stats(void) {
    proc_lock_enter();
    proc_refresh_runtime_stats_internal(false, true, proc_account_now_usec());
    proc_lock_leave();
}

void proc_refresh_idle_runtime_stats(void) {
    proc_lock_enter();
    proc_refresh_runtime_stats_internal(true, false, proc_account_now_usec());
    proc_lock_leave();
}

void proc_get_core_runtime_stats(uint32_t* core_procs, uint32_t* core_idles, uint32_t* core_kernels, uint32_t cores) {
    uint64_t now_usec = proc_account_now_usec();

    if(core_procs != NULL)
        memset(core_procs, 0, sizeof(uint32_t)*cores);
    if(core_idles != NULL)
        memset(core_idles, 0, sizeof(uint32_t)*cores);
    if(core_kernels != NULL)
        memset(core_kernels, 0, sizeof(uint32_t)*cores);

    proc_lock_enter();
    proc_refresh_runtime_stats_internal(true, true, now_usec);

    for (uint32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* proc = _task_table[i];
        uint32_t core;
        uint64_t load;

        if (proc == NULL || proc->info.state == UNUSED || proc->info.state == ZOMBIE)
            continue;
        core = proc->info.core;
        if(core >= cores)
            continue;

        if(proc->is_core_idle_proc) {
            if(core_idles != NULL)
                core_idles[core] = proc->info.run_usec;
            continue;
        }

        if(core_procs == NULL)
            continue;
        load = (uint64_t)core_procs[core] + proc->info.run_usec;
        if(load > 1000000ULL)
            load = 1000000ULL;
        core_procs[core] = (uint32_t)load;
    }

    if(core_kernels != NULL) {
        for(uint32_t core = 0; core < cores; core++) {
            uint32_t idle = core_idles != NULL ? core_idles[core] : 0;
            uint32_t proc = core_procs != NULL ? core_procs[core] : 0;
            uint32_t residual = 0;

            if(idle > 1000000U)
                idle = 1000000U;
            if(proc > 1000000U)
                proc = 1000000U;

            if(idle + proc < 1000000U)
                residual = 1000000U - idle - proc;
            core_kernels[core] = residual;
        }
    }

    proc_lock_leave();
}

/* proc_init initializes the process sub-system. */
int32_t procs_init(void) {
    _use_core_id = 0;
    _ipc_uid = 0;
    _proc_uuid = 0;
    _core_proc_ready = false;
    _run_window_start_usec = proc_account_now_usec();
    int32_t i;

    uint32_t size = _kernel_config.max_task_num*sizeof(proc_t*);
    _task_table = (proc_t**)kmalloc(size);
    /* never write through a failed allocation: kernel.c halts on the
       non-zero return instead of taking the NULL deref below */
    if(_task_table == NULL)
        return -1;
    for (i = 0; i < _kernel_config.max_task_num; i++) {
        _task_table[i] = NULL;
    }

    _core_proc_pid = -1;
#ifdef KERNEL_SMP
    _proc_spin = 0;
    _proc_lock_owner = -1;
    _proc_lock_depth = 0;
#endif

    for (i = 0; i < CPU_MAX_CORES; i++) {
        _current_proc[i] = -1;
        queue_init(&_ready_queue[i]);
        queue_init(&_mail_inbox[i]);
    }
    queue_init(&_interrupt_timeout_queue);
    queue_init(&_ipc_timeout_queue);
    queue_init(&_priority_update_queue);

    return 0;
}

/*
 * The watchdog/ageing lists link each task through an item embedded in its
 * proc_t (see <kernel/proc.h>), so tracking allocates nothing and cannot
 * fail. A task already on the list keeps its place.
 */
static inline void proc_track_timeout_queue(queue_t* q, queue_item_t* it, proc_t* proc) {
    if(!queue_linked_on(it, q))
        queue_link(q, it, proc);
}

static inline void proc_track_priority_update(proc_t* proc) {
    if(proc == NULL || proc->is_core_idle_proc)
        return;
    if(proc->info.state != READY && proc->info.state != RUNNING)
        return;
    proc_track_timeout_queue(&_priority_update_queue, &proc->priority_item, proc);
}

static inline void proc_untrack_priority_update(proc_t* proc) {
    if(proc != NULL)
        queue_unlink(&proc->priority_item);
}

void proc_track_interrupt_timeout(proc_t* proc) {
    proc_lock_enter();
    if(proc == NULL || proc->space == NULL ||
            proc->space->interrupt.state == INTR_STATE_IDLE) {
        proc_lock_leave();
        return;
    }
    proc_track_timeout_queue(&_interrupt_timeout_queue, &proc->interrupt_timeout_item, proc);
    proc_lock_leave();
}

void proc_untrack_interrupt_timeout(proc_t* proc) {
    proc_lock_enter();
    if(proc != NULL)
        queue_unlink(&proc->interrupt_timeout_item);
    proc_lock_leave();
}

void proc_track_ipc_timeout(proc_t* proc) {
    proc_lock_enter();
    if(proc == NULL || proc->space == NULL ||
            proc_ipc_task_count(proc) == 0) {
        proc_lock_leave();
        return;
    }
    proc_track_timeout_queue(&_ipc_timeout_queue, &proc->ipc_timeout_item, proc);
    proc_lock_leave();
}

void proc_untrack_ipc_timeout(proc_t* proc) {
    proc_lock_enter();
    if(proc != NULL)
        queue_unlink(&proc->ipc_timeout_item);
    proc_lock_leave();
}

/* A proc_t is about to be released: nothing may keep a link into it. */
static inline void proc_unlink_queues(proc_t* proc) {
    proc_lock_enter();
    queue_unlink(&proc->ready_item);
    queue_unlink(&proc->priority_item);
    queue_unlink(&proc->interrupt_timeout_item);
    queue_unlink(&proc->ipc_timeout_item);
    proc_lock_leave();
}

int32_t  proc_childof(proc_t* proc, proc_t* parent) {
    while(proc != NULL) {
        if(proc == parent)
            return 0;
        proc = proc_get(proc->info.father_pid);
    }
    return -1;
}

proc_t* proc_get(int32_t pid) {
    if(_task_table == NULL || pid < 0 || pid >= _kernel_config.max_task_num)
        return NULL;

    /* Acquire pairs with the release stores that publish/unpublish a slot
     * (proc_create / proc_funeral / the reapers): a reader that sees a live
     * pointer also sees everything initialized before the publication, and
     * the pointed-to proc_t survives at least one grace period after the
     * slot goes NULL (call_rcu in proc_free_struct). */
    proc_t* p = rcu_dereference(_task_table[pid]);
    /* Slots are NULL before creation and after proc_funeral(). */
    if(p == NULL || p->info.state == UNUSED || p->info.state == ZOMBIE)
        return NULL;
    return p;
}

proc_t* proc_get_by_uuid(uint32_t uuid) {
    for (uint32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* proc = rcu_dereference(_task_table[i]);
        if(proc == NULL || proc->info.uuid != uuid)
            continue;
        if(proc->info.state == UNUSED || proc->info.state == ZOMBIE)
            continue;
        return proc;
    }
    /* no match: must not fall back to whatever the last slot holds */
    return NULL;
}

proc_t* get_current_proc(void) {
    uint32_t core_id = get_core_id();
    proc_t* cproc = proc_get(_current_proc[core_id]);
    if(cproc == NULL || cproc->info.state == UNUSED || cproc->info.state == ZOMBIE)
        return NULL;
    return cproc;
}

proc_t* get_current_core_proc(uint32_t core) {
    proc_t* cproc = proc_get(_current_proc[core]);
    if(cproc == NULL || cproc->info.state == UNUSED || cproc->info.state == ZOMBIE)
        return NULL;
    return cproc;
}

void set_current_proc(proc_t* proc) {
    uint32_t core_id = get_core_id();
    proc_t* cproc = proc_get(_current_proc[core_id]);
    uint64_t now_usec = proc_account_now_usec();

    if(cproc != NULL && cproc != proc)
        proc_account_switch_out(cproc, now_usec);

    if(proc == NULL) {
        _current_proc[core_id] = -1;
        return;
    }

    if(proc->info.core == core_id) {
        _current_proc[core_id] = proc->info.pid;
        if(cproc != proc || !proc->run_accounting_active)
            proc_account_switch_in(proc, now_usec);
    }
}

void proc_account_pause_current(void) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL)
        return;
    proc_lock_enter();
    proc_account_switch_out(cproc, proc_account_now_usec());
    proc_lock_leave();
}

void proc_account_resume_current(void) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->info.state != RUNNING || cproc->run_accounting_active)
        return;
    proc_lock_enter();
    proc_account_switch_in(cproc, proc_account_now_usec());
    proc_lock_leave();
}

static inline uint32_t proc_get_user_stack_pages(proc_t* proc) {
    if(proc->info.type == TASK_TYPE_PROC)
        return STACK_PAGES;
    return THREAD_STACK_PAGES;
}

static inline ewokos_addr_t proc_get_user_stack_base(proc_t* proc) {
    if(proc->info.type == TASK_TYPE_PROC)
        return USER_STACK_TOP - STACK_PAGES*PAGE_SIZE;
    return proc->thread_stack_base;
}

/*
 * user_ptr_ok - validate a user-supplied buffer [ptr, ptr+size) before the
 * kernel dereferences it on the caller's behalf.
 *
 * Syscalls run on the calling proc's page tables, and the kernel image is
 * mapped at KERNEL_BASE in EVERY address space, so an unchecked pointer at or
 * above KERNEL_BASE would let a process steer kernel reads/writes into kernel
 * memory. This is a pure address-range predicate (no page-table walk): it
 * rejects wrap-around, the null pointer, and any range reaching into kernel VA
 * (USER_STACK_TOP == KERNEL_BASE - PAGE_SIZE, so the guard page below the
 * kernel is excluded too). Legitimate buffers live in the program image, heap
 * (base can be as low as 0x400), shm window or user stack - all strictly below
 * USER_STACK_TOP - so they always pass. Deliberately does NOT require the
 * range to be currently mapped: an unmapped-but-in-range pointer simply faults
 * and is handled by the normal user data-fault path.
 */
bool user_ptr_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size) {
    if(proc == NULL || proc->space == NULL)
        return false;
    ewokos_addr_t end = ptr + size;
    if(end < ptr)              /* wrap-around / overflow */
        return false;
    if(ptr == 0)              /* null */
        return false;
    if(end > USER_STACK_TOP)  /* touches kernel VA or the guard page below it */
        return false;
    return true;
}

/*
 * Weak default for targets without a PTE permission query: any mapped page is
 * reported user read-write, which keeps the mapped/unmapped half of the checks
 * below working. Every in-tree arch overrides this in its proc_arch.c.
 */
__attribute__((weak)) int32_t arch_user_page_access(page_dir_entry_t* vm, ewokos_addr_t vaddr) {
    return (resolve_phy_address(vm, vaddr) != 0) ? 2 : -1;
}

/* the ranges data_abort_handler() backs on demand (see irq.c) */
static inline bool user_lazy_range(proc_t* proc, ewokos_addr_t addr) {
    if(addr >= proc->space->rw_heap_base && addr < proc->space->heap_size)
        return true;
    return (addr >= USER_STACK_BOTTOM && addr < USER_STACK_TOP);
}

/*
 * user_ptr_ok() only proves [ptr, ptr+size) is user VA. A kernel-mode access
 * to a page that is in range but unmapped (or, for a store, read-only) takes
 * a same-EL data abort, and data_abort_handler() can only repair that inside
 * the heap/stack - anywhere else it has to halt the machine, so a bad pointer
 * from any process would stop the whole system. Walk the page tables up front
 * instead: every page must already be accessible, or lie in the lazily backed
 * heap/stack, in which case it is backed (or its COW share broken) right here
 * so an out-of-memory condition fails the syscall rather than the fault
 * handler. Breaking COW before the store also keeps the kernel from writing
 * through a page still shared with a fork peer on arches whose kernel mapping
 * of a user read-only page is writable. Caller holds kernel_lock, which is
 * what keeps the page tables stable between this check and the access.
 */
static bool user_range_prepare(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size, bool write) {
    if(!user_ptr_ok(proc, ptr, size))
        return false;
    if(size == 0)
        return true;
    if(proc->space->vm == NULL)
        return false;

    ewokos_addr_t page = ALIGN_DOWN(ptr, PAGE_SIZE);
    ewokos_addr_t last = ALIGN_DOWN(ptr + size - 1, PAGE_SIZE);
    while(true) {
        int32_t access = arch_user_page_access(proc->space->vm, page);
        if(access == 0)
            return false; /* mapped, but not for user mode */
        if(access < 0 || (write && access != 2)) {
            /* A writable ELF segment can start part-way through its first
             * page. After fork validate the first requested byte, exactly
             * as a user write fault would, before breaking COW on the page. */
            if(!user_lazy_range(proc, page < ptr ? ptr : page))
                return false;
            if(proc_fault_in_page(proc, page) != 0)
                return false;
        }
        if(page == last)
            break;
        page += PAGE_SIZE;
    }
    return true;
}

bool user_read_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size) {
    return user_range_prepare(proc, ptr, size, false);
}

bool user_write_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size) {
    return user_range_prepare(proc, ptr, size, true);
}

/*
 * Length of the user string at str, or -1 when it is not NUL-terminated
 * within max bytes or runs into memory the kernel cannot read. Validates one
 * page at a time so the scan never leaves checked memory.
 */
int32_t user_strnlen(proc_t* proc, const char* str, uint32_t max) {
    ewokos_addr_t p = (ewokos_addr_t)str;
    uint32_t len = 0;
    while(len < max) {
        uint32_t chunk = (uint32_t)(PAGE_SIZE - (p & (PAGE_SIZE - 1)));
        if(chunk > max - len)
            chunk = max - len;
        if(!user_read_ok(proc, p, chunk))
            return -1;
        for(uint32_t i = 0; i < chunk; i++) {
            if(((const char*)p)[i] == 0)
                return (int32_t)(len + i);
        }
        len += chunk;
        p += chunk;
    }
    return -1;
}

static int32_t map_stack(proc_t* proc, ewokos_addr_t* stacks,
        ewokos_addr_t base, uint32_t pages, uint32_t initial_pages) {
    uint32_t first;
    uint32_t i;

    if(initial_pages > pages)
        initial_pages = pages;
    first = pages - initial_pages;
    memset(stacks, 0, pages * sizeof(ewokos_addr_t));

    /*
     * Stack virtual ranges are reserved in full, but AArch64 worker stacks
     * only need a few top pages initially. Missing pages grow through the
     * existing user translation-fault path as the stack moves downward.
     * Build the initial mapping transactionally: publishing V2P(NULL) after
     * kalloc exhaustion creates an address-size-fault PTE (0xFFC080000000 on
     * qcom8gen3) and turns a recoverable OOM into a nested kernel abort.
     */
    for(i=first; i<pages; i++) {
        void* page = kalloc_page();
        if(page == NULL)
            goto failed;
        memset(page, 0, PAGE_SIZE);
        if(map_page_ref(proc->space->vm,
                    base + PAGE_SIZE*i,
                    V2P(page),
                    AP_RW_RW, PTE_ATTR_WRBACK) != 0) {
            kfree_page(page);
            goto failed;
        }
        stacks[i] = (ewokos_addr_t)page;
        arch_mark_stack_pte_noexec(proc->space->vm, base + PAGE_SIZE*i);
    }
    /* Descriptor publication is arch-specific: aarch64 walks tables as
     * cacheable/PIPT-coherent so a TLB-only invalidate suffices, while ARMv7
     * walks non-cacheable and its flush_tlb_nosweep() does the full D-cache
     * publish. Either way the fresh stack PTEs are visible to the walker. */
    flush_tlb_nosweep();
    return 0;

failed:
    while(i > first) {
        i--;
        if(stacks[i] != 0) {
            unmap_page_ref(proc->space->vm, base + PAGE_SIZE*i);
            stacks[i] = 0;
        }
    }
    if(unmap_page_ref_commit() == 0)
        flush_tlb_nosweep();
    return -1;
}

static void unmap_stack(proc_t* proc, ewokos_addr_t* stacks, ewokos_addr_t base, uint32_t pages) {
    uint32_t i;
    for(i=0; i<pages; i++) {
        ewokos_addr_t vaddr = base + PAGE_SIZE*i;
        if(resolve_phy_address(proc->space->vm, vaddr) != 0)
            unmap_page_ref(proc->space->vm, vaddr);
        stacks[i] = 0;
    }
    /* unmap_page published the invalid descriptor per-line: TLB-only. */
    if(unmap_page_ref_commit() == 0)
        flush_tlb_nosweep();
}

/*
 * Thread stacks are plain kmalloc_vm blocks: the kernel allocator claims
 * pages from general RAM and maps them into the owner's vm inside the
 * KMALLOC_VM window. No per-process reserved VA region, no slot table and
 * no per-proc thread cap - every stack is allocated and reclaimed
 * independently, and exhaustion simply fails the allocation.
 */
ewokos_addr_t thread_stack_alloc(proc_t* proc) {
    ewokos_addr_t base = (ewokos_addr_t)kmalloc_vm(proc->space->vm,
            THREAD_STACK_PAGES*PAGE_SIZE);
    if(base == 0)
        return 0;
    for(uint32_t i = 0; i < THREAD_STACK_PAGES; i++)
        arch_mark_stack_pte_noexec(proc->space->vm, base + PAGE_SIZE*i);
    flush_tlb_nosweep();
    return base;
}

void thread_stack_free(proc_t* proc, ewokos_addr_t base) {
    if(base == 0 || proc->space == NULL)
        return;
    kfree_vm(proc->space->vm, (void*)base);
}

/*
 * Interrupt, signal and single-task ipc handlers each run on a private
 * stack that is mapped on first use. Whoever commits to an injection must
 * get the stack FIRST: by the time proc_switch() rewrites the frame it is
 * too late to back out, and a failed allocation there used to leave sp at a
 * few bytes below THREAD_STACK_PAGES*PAGE_SIZE - inside the heap.
 */
bool proc_inject_stack_ready(proc_t* proc, ewokos_addr_t* stack) {
    if(proc == NULL || proc->space == NULL || stack == NULL)
        return false;
    if(*stack == 0)
        *stack = thread_stack_alloc(proc);
    return *stack != 0;
}

static inline void* proc_get_mem_tail(void* p) {
    proc_t* proc = (proc_t*)p;
    return (void*)proc->space->heap_size;
}

/* proc_shrink_memory shrinks the heap size of the given process. */
static void proc_shrink_mem(proc_t* proc, int32_t page_num) {
    if(page_num <= 0)
        return;

    int32_t i;
    for (i = 0; i < page_num; i++) {
        /* nothing left below the break: never step under address 0 */
        if (proc->space->heap_size < PAGE_SIZE)
            break;
        ewokos_addr_t virtual_addr = proc->space->heap_size - PAGE_SIZE;
        unmap_page_ref(proc->space->vm, virtual_addr);
        proc->space->heap_size -= PAGE_SIZE;
    }
    /* heap descriptors published per-line by unmap_page_ref: TLB-only. */
    if(unmap_page_ref_commit() == 0)
        flush_tlb_nosweep();
}

/*
 * Release fully-free interior heap pages back to the kernel without moving
 * the break (madvise(DONTNEED)-style). The user allocator hands over a range
 * it knows is dead; whole pages inside it are unmapped and their physical
 * frames freed. heap_size/heap_used stay untouched, so the sbrk break and
 * every live allocation above the hole keep their addresses. Reuse of a
 * released page faults through is_user_heap_or_stack_fault() ->
 * copy_on_write(), which already backs unmapped heap addresses with fresh
 * zero pages. Only the sbrk heap [malloc_base, heap_size) is eligible -
 * releasing loaded-image pages below malloc_base would zero globals on
 * refault.
 */
int32_t proc_release_mem(proc_t* proc, ewokos_addr_t addr, ewokos_addr_t size) {
    if(proc == NULL || proc->space == NULL || proc->space->vm == NULL)
        return -1;
    if(!arch_proc_heap_release_enabled())
        return 0;
    if(size == 0)
        return 0;

    ewokos_addr_t base = proc->space->malloc_base;
    ewokos_addr_t end = addr + size;
    if(end < addr || addr < base || end > proc->space->heap_size)
        return -1;

    /* Round inward so partial edge pages - which may carry a live block
     * header or the previous block's tail - are never released. */
    ewokos_addr_t v = ALIGN_UP(addr, PAGE_SIZE);
    ewokos_addr_t stop = ALIGN_DOWN(end, PAGE_SIZE);
    int32_t released = 0;
    for(; v < stop; v += PAGE_SIZE) {
        /* Already-released holes resolve to 0: skip them, both to keep the
         * return count honest and because unmap_page_ref() must not touch
         * the refcount of physical page 0. */
        if(resolve_phy_address(proc->space->vm, v) == 0)
            continue;
        unmap_page_ref(proc->space->vm, v);
        released++;
    }
    if(released > 0 && unmap_page_ref_commit() == 0)
        flush_tlb_nosweep();
    return released;
}

/* proc_exapnad_memory expands the heap size of the given process. */
static int32_t proc_expand_mem(proc_t *proc, int32_t page_num) {
    int32_t i;
    int32_t res = 0;

    if(page_num <= 0)
        return 0;

    /*
     * Bound the sbrk heap only when the DMA-reachable range starts above 4GB
     * (a BSP may place it at the top of RAM): the heap then grows toward it
     * and must stop at it. On the legacy low layout the range sits right
     * above the kernel image - a few MB on boards that load low (e.g. raspix)
     * - dead in the middle of the natural heap range, so no VA bound applies
     * there; heaps that grow past it just overlay the (per-process, user-half)
     * identity mapping in their own address space, as they always have. Real
     * exhaustion is still caught below by kalloc_page().
     */
    if(_sys_info.sys_dma.phy_base > (4ull*GB) &&
            proc->space->heap_size + (ewokos_addr_t)page_num * PAGE_SIZE >
                _sys_info.sys_dma.phy_base) {
        printf("proc expand hit heap limit 0x%llx, pid:%d(%s)\n",
                (unsigned long long)_sys_info.sys_dma.phy_base,
                proc->info.pid,
                proc->info.cmd);
        return -1;
    }

    /*
     * The heap grows up from 0 and everything above DL_WINDOW_BASE (dl
     * window, kmalloc vm, shm window, user stack) belongs to somebody else:
     * a break pushed past it would map heap pages over those PTEs.
     */
    ewokos_addr_t grow = (ewokos_addr_t)page_num * PAGE_SIZE;
    if(proc->space->heap_size > DL_WINDOW_BASE ||
            grow > (DL_WINDOW_BASE - proc->space->heap_size))
        return -1;

    /*
     * A request that cannot be met is refused up front instead of draining
     * the page allocator to the last page and handing it all back: that
     * loop runs with the kernel locked and starves every other task of
     * memory (and time) for nothing.
     */
    if(grow > get_free_mem_size()) {
        printf("proc expand refused, free mem size: (0x%llx), pid:%d(%s), pages ask:%d\n",
                (unsigned long long)get_free_mem_size(),
                proc->info.pid,
                proc->info.cmd,
                page_num);
        return -1;
    }

    for (i = 0; i < page_num; i++) {
        void *page = kalloc_page();
        if(page == NULL) {
            printf("proc expand failed!! free mem size: (0x%llx), pid:%d(%s), pages ask:%d\n",
                    (unsigned long long)get_free_mem_size(),
                    proc->info.pid,
                    proc->info.cmd,
                    page_num);
            proc_shrink_mem(proc, i);
            res = -1;
            break;
        }
        memset(page, 0, PAGE_SIZE);
        if(map_page_ref(proc->space->vm,
                proc->space->heap_size,
                V2P(page),
                AP_RW_RW, PTE_ATTR_WRBACK) != 0) {
            /* page-table OOM: the page never got mapped, so it is still ours */
            kfree_page(page);
            proc_shrink_mem(proc, i);
            res = -1;
            break;
        }
        proc->space->heap_size += PAGE_SIZE;
    }
    /* Descriptor publication is arch-specific: aarch64 walks tables as
     * cacheable/PIPT-coherent (TLB-only invalidate is enough), while ARMv7
     * walks non-cacheable and its flush_tlb_nosweep() does the full D-cache
     * publish so the new heap PTEs reach the walker. The memset zeros stay
     * dirty in the coherent D-cache; any DMA/GPU handoff is cleaned by the
     * driver or the address-space switch. */
    flush_tlb_nosweep();
    return res;
}

void proc_space_activate(proc_space_t* space) {
    /* Root tables are kalloc_contig direct-map runs, but resolve through the
     * kernel tables anyway: resolve_phy_address handles any kernel VA, so
     * loading TTBR can never pick up a bogus linear V2P() result. */
    set_translation_table_base_asid(
            resolve_phy_address(_kernel_info.kernel_vm, (ewokos_addr_t)space->vm),
            proc_space_asid(space));
}


static int32_t proc_init_space(proc_t* proc) {
    ewokos_addr_t run = 0;
    uint32_t run_pages = 0;
    page_dir_entry_t *vm = vm_root_alloc(&run, &run_pages);
    if(vm == NULL) {
        return -1;
    }

    proc->space = (proc_space_t*)kmalloc(sizeof(proc_space_t));
    if(proc->space == NULL) {
        vm_root_free(run, run_pages);
        return -1;
    }
    set_vm(vm);
    memset(proc->space, 0, sizeof(proc_space_t));

    proc->space->process_id = proc->sid;
    proc->space->asid = asid_alloc();
    proc->space->vm = vm;
    proc->space->vm_run = run;
    proc->space->vm_run_pages = run_pages;
    /* fresh owner of this ASID: nothing from the previous holder may linger */
    if(proc->space->asid != 0)
        flush_tlb_asid(proc->space->asid);
    proc->space->heap_size = 0;
    proc->space->heap_used = 0;
    proto_init(&proc->space->signal.saved_ipc_res.data);
    proto_init(&proc->space->ipc_server.saved_ipc_res.data);
    proto_init(&proc->space->interrupt.saved_ipc_res.data);
    for(int i = 0; i < IPC_CTX_MAX; i++)
        proto_init(&proc->space->ipc_server.tasks[i].arg_ret);
    proto_init(&proc->space->interrupt.ipc_res.data);
    return 0;
}

static inline void proc_ipc_res_snapshot_clear(ipc_res_t* ipc_res) {
    if(ipc_res == NULL)
        return;
    proto_clear(&ipc_res->data);
    ipc_res->uid = 0;
    ipc_res->state = IPC_IDLE;
}

static inline void proc_ipc_res_snapshot_release(ipc_res_t* ipc_res) {
    if(ipc_res == NULL)
        return;
    proto_release(&ipc_res->data);
    ipc_res->uid = 0;
    ipc_res->state = IPC_IDLE;
}

/*
 * A handler injected into the main context borrows the task's reply slot
 * for the calls it makes itself, so the slot of the flow underneath is
 * parked in the handler's snapshot for the duration and handed back by
 * proc_restore_state(). It is a hand-over, not a copy: nothing is
 * allocated, so it cannot fail, and there is exactly one slot holding a
 * given request - proc_ipc_client_res() delivers the reply there even while
 * the flow that asked for it is parked. A copy taken earlier (when the
 * handler was merely queued) went stale as the task kept running and then
 * wiped a reply that arrived in between.
 *
 * The slot parked is the one the handler is about to use, i.e. what
 * proc_cur_ipc_res() selects: the task's own, or the interrupt slot when a
 * signal/ipc handler lands on top of an interrupt handler. Which one it was
 * is recorded so it goes back to the same place.
 */
#define IPC_RES_PARKED_TASK 1
#define IPC_RES_PARKED_INTR 2

static inline void proc_ipc_res_park(proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res) {
    ipc_res_t* live = proc_cur_ipc_res(proc);
    saved_ipc_res->uid = live->uid;
    saved_ipc_res->state = live->state;
    proto_move(&saved_ipc_res->data, &live->data);
    live->uid = 0;
    live->state = IPC_IDLE;
    saved_state->ipc_res_parked = (live == &proc->ipc_res) ? IPC_RES_PARKED_TASK : IPC_RES_PARKED_INTR;
}

static inline void proc_ipc_res_unpark(proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res) {
    ipc_res_t* live = &proc->ipc_res;
    if(saved_state->ipc_res_parked == IPC_RES_PARKED_INTR && proc->space != NULL)
        live = &proc->space->interrupt.ipc_res;
    live->uid = saved_ipc_res->uid;
    live->state = saved_ipc_res->state;
    proto_move(&live->data, &saved_ipc_res->data);
    saved_ipc_res->uid = 0;
    saved_ipc_res->state = IPC_IDLE;
}

static inline void proc_resume_after_timeout(proc_t* proc) {
    if(proc == NULL)
        return;
    if(proc->info.state == READY || proc->info.state == RUNNING) {
        proc_ready(proc);
        return;
    }

    /*
     * A timed-out interrupt/IPC service must not restore the server back into
     * a parked BLOCK/SLEEPING/WAIT state forever, otherwise it never returns
     * to its main loop to accept the next request.
     */
    if(proc->info.state == BLOCK ||
            proc->info.state == SLEEPING ||
            proc->info.state == WAIT) {
        proc_wakeup_by(proc, PROC_WAKE_FORCE);
    }
}

/*
 * Taken when a handler is queued, before the wake that will run it changes
 * the task's state. The frame and the reply slot are captured later, by
 * proc_switch() at the moment the handler is injected: until then the task
 * may still run its own flow and both keep changing.
 */
void proc_save_state(proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res) {
    saved_state->state = proc->info.state;
    saved_state->sleep_counter = proc->sleep_counter;
    saved_state->ipc_res_parked = 0;
    /* released here so that parking the slot at injection frees nothing */
    proc_ipc_res_snapshot_release(saved_ipc_res);
}

void proc_restore_state(context_t* ctx, proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res) {
    /*
     * Backstop. A snapshot is wiped once it has been applied, and no live
     * task is ever saved as UNUSED, so this is a restore with nothing
     * behind it. Applying it would mark the task UNUSED (the slot is then
     * neither runnable nor reapable) and load an all-zero frame - a mode
     * field of 0 is not a valid user mode on arm32, and zero selectors
     * fault the iret on x86. The callers gate on their own "handler is
     * open" state; this only keeps a missed case from reaching the frame.
     */
    if(saved_state->state == UNUSED) {
        proc_ipc_res_snapshot_clear(saved_ipc_res);
        return;
    }
    proc->info.state = saved_state->state;
    proc->sleep_counter = saved_state->sleep_counter;
    /* a handler that was never injected never took the slot */
    if(saved_state->ipc_res_parked != 0)
        proc_ipc_res_unpark(proc, saved_state, saved_ipc_res);
    memcpy(ctx, &saved_state->ctx, sizeof(context_t));
    memset(saved_state, 0, sizeof(saved_state_t));
    proc_ipc_res_snapshot_clear(saved_ipc_res);
}

/*
 * True while the task's registers live on a cpu rather than in proc->ctx,
 * i.e. it is the current task of its core. A task keeps the core it was
 * created on, so the per-core current pid is never stale for one that has
 * been switched out.
 *
 * The watchdogs below put the restored scene into proc->ctx and use
 * restore_pending to tell proc_switch() to drop the frame the handler is
 * still running on. That is only right while such a frame exists. For a
 * task that is off cpu proc->ctx already is the scene it resumes from, and
 * a restore_pending left behind makes its NEXT switch-out throw away a
 * whole time slice of the restored context instead - the registers go back
 * to where they were at switch-in while the memory does not.
 */
static inline bool proc_frame_live(proc_t* proc) {
    return proc->info.core < CPU_MAX_CORES &&
            _current_proc[proc->info.core] == proc->info.pid;
}

static void proc_interrupt_timeout(proc_t* proc) {
    if(proc == NULL || proc->space == NULL) {
        return;
    }

    proc_interrupt_t* intr = &proc->space->interrupt;
    uint32_t interrupt = intr->interrupt;
    uint32_t intr_state = intr->state;
    bool discard = (intr_state == INTR_STATE_WORKING) && proc_frame_live(proc);
    intr->counter = 0;
    intr->state = INTR_STATE_IDLE;
    proc_untrack_interrupt_timeout(proc);

    if(proc->info.state != UNUSED && proc->info.state != ZOMBIE) {
        /*
         * START means the request was queued but proc_switch() has not
         * injected it: saved_state.ctx was never captured (it is still the
         * zeroes left by the previous restore) and the task's own frame is
         * the one to keep. Only the state/ipc_res half of the snapshot is
         * real, so feed the restore the frame it would otherwise destroy.
         */
        if(intr_state != INTR_STATE_WORKING)
            memcpy(&intr->saved_state.ctx, &proc->ctx, sizeof(context_t));
        proc_restore_state(&proc->ctx, proc, &intr->saved_state, &intr->saved_ipc_res);
        intr->restore_pending = discard ? 1 : 0;
        proc_resume_after_timeout(proc);
    }
    else {
        intr->restore_pending = 0;
    }

    intr->entry = 0;
    intr->data = 0;
    intr->interrupt = 0;

    interrupt_abort_pending(proc, interrupt);
    if(interrupt_registered(interrupt)) {
        irq_enable_arch(interrupt);
    }

    proc_interrupt_wakeup(proc);
#ifdef KERNEL_SMP
    if(intr->restore_pending != 0 &&
            _cpu_cores[proc->info.core].actived &&
            proc->info.core != get_core_id()) {
        _cpu_cores[proc->info.core].need_resched = 1;
        ipi_send(proc->info.core);
    }
#endif
}

static void proc_ipc_timeout(proc_t* proc) {
    if(proc == NULL || proc->space == NULL) {
        return;
    }

    ipc_server_t* server = &proc->space->ipc_server;
    ipc_task_t* ipc = proc_ipc_get_task(proc);
    proc_t* client_proc = NULL;
    uint32_t client_uid = 0;

    if(ipc == NULL || ipc->state == IPC_IDLE) {
        server->do_switch = false;
        server->restore_pending = 0;
        return;
    }

    if(ipc->client_pid > 0) {
        client_proc = proc_ipc_get_client(ipc);
        client_uid = ipc->uid;
    }
    /*
     * The handler frame only exists once proc_switch() injected it. Before
     * that (do_switch still set: IPC_LAZY, or a server that has not been
     * switched in yet) saved_state.ctx is not captured and the server is
     * still running its own frame - restoring would load zeroes over
     * proc->ctx, and restore_pending would then make proc_switch() throw
     * the live frame away for it.
     */
    bool injected = server->working;
    bool discard = injected && proc_frame_live(proc);
    server->do_switch = false;
    server->working = false;
    if(!injected)
        memcpy(&server->saved_state.ctx, &proc->ctx, sizeof(context_t));
    proc_restore_state(&proc->ctx, proc, &server->saved_state, &server->saved_ipc_res);
    server->restore_pending = discard ? 1 : 0;
    proc_resume_after_timeout(proc);

    if(client_proc != NULL &&
            client_proc->info.state != UNUSED &&
            client_proc->info.state != ZOMBIE) {
        ipc_res_t* cres = proc_ipc_client_res(client_proc, ipc);
        if(cres != NULL && cres->uid == client_uid) {
            cres->uid = 0;
            cres->state = IPC_IDLE;
            proto_clear(&cres->data);
        }
    }

    proc_ipc_close(proc, ipc);

    if(client_proc != NULL &&
            client_proc->info.state != UNUSED &&
            client_proc->info.state != ZOMBIE) {
        proc_wakeup(client_proc);
    }

    proc_ipc_wakeup(proc);
    if(proc_ipc_get_task(proc) != NULL) {
        proc_save_state(proc, &server->saved_state, &server->saved_ipc_res);
        server->do_switch = true;
        proc_resume_after_timeout(proc);
    }
#ifdef KERNEL_SMP
    if(server->restore_pending != 0 &&
            _cpu_cores[proc->info.core].actived &&
            proc->info.core != get_core_id()) {
        _cpu_cores[proc->info.core].need_resched = 1;
        ipi_send(proc->info.core);
    }
#endif
}

void proc_switch_multi_core(context_t* ctx, proc_t* to, uint32_t core) {
    if(to->info.core == core) {
        proc_lock_enter();
        if(to->info.state != RUNNING) {
            proc_wakeup_all_state(to);
        }
        /* Keep wake bookkeeping and the direct handoff atomic. proc_switch
         * consumes the target's ready membership before marking it RUNNING. */
        proc_switch(ctx, to, true);
        proc_lock_leave();
    }
    else {
#ifdef KERNEL_SMP
        /*
         * IPC dispatch can target a server that is sleeping or blocked on
         * another core.  Waking it with proc_ready() alone leaves the
         * nested saved_state copies untouched, so a concurrent restore path
         * can still drag the server back to SLEEPING/BLOCK and lose the
         * wakeup.  Reuse the full proc_wakeup() path so both the visible
         * state and the saved nested states become READY before the remote
         * core is kicked.
         */
        proc_wakeup(to);
#endif
    }
}

/* Funded work may regain the head after preemption, but only for
 * the CPU time actually transferred. Never bypass the selected task. */
static bool funded_slice(proc_t* p) {
    const struct mailbox_call* t = p->mb_donors;
    if(!t || !t->remaining_us) return false;
    uint64_t now = proc_mailbox_runtime(p);
    uint64_t hz = mailbox_budget_hz();
    return now >= p->mb_stamp &&
        mailbox_spent(t->remaining_us, t->fraction, now - p->mb_stamp, hz) < (uint64_t)t->remaining_us * hz;
}

static inline bool below_run_cap(proc_t* next, uint32_t core);

void proc_switch(context_t* ctx, proc_t* to, bool quick){
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    if(to == NULL) {
        proc_lock_leave();
        return;
    }

    /* Direct handoffs bypass the picker. A scheduled task can also lose
     * its slot between selection and switch. Recheck at commit under the
     * recursive proc lock, requeue even a premarked RUNNING target and
     * select once without recursively switching or losing a blocked caller. */
    if(!below_run_cap(to, to->info.core)) {
        proc_ready(to);
        to = proc_get_next_ready();
        if(!to)
            to = _cpu_cores[get_core_id()].idle_proc;
        quick = false;
    }

    /* schedule() pops its target, but IPC dispatch and pool completion can
     * hand off directly after proc_wakeup() enqueues it. Consume membership
     * here for every switch path, including a switch back to the same task. */
    proc_queue_remove_all(to);

    if(cproc != NULL && cproc->info.state != UNUSED) {
        if(cproc->info.type == TASK_TYPE_PROC &&
                cproc->space != NULL &&
                (cproc->space->interrupt.restore_pending != 0 ||
                 cproc->space->ipc_server.restore_pending != 0)) {
            memcpy(ctx, &cproc->ctx, sizeof(context_t));
            cproc->space->interrupt.restore_pending = 0;
            cproc->space->ipc_server.restore_pending = 0;
        }
        else {
            memcpy(&cproc->ctx, ctx, sizeof(context_t));
#ifdef ARCH_FPU_STATE_SIZE
            /*
             * Capture the outgoing proc's still-live x87/SSE state. Nothing in
             * the kernel touched xmm on the way here (-mno-sse, memcpy is rep
             * movsq), so fxsave reflects exactly what the proc left in the
             * registers. Not done in the restore_pending branch above: that
             * path discards the transient injection-handler state and resumes
             * cproc's saved ctx, whose fpu image is already in cproc->ctx.fpu.
             */
            arch_fpu_save(cproc->ctx.fpu);
#endif
        }
    }

    /*
     * Threads share the owner's address space, so a switch between two
     * contexts of the SAME space (e.g. an ipc client thread and a pool
     * worker thread, or any two threads of one proc) keeps the current
     * translation table - reloading the same base would only force a
     * pointless TLB flush.
     */
    if(cproc != to &&
            (cproc == NULL || cproc->space != to->space)) {
        proc_space_activate(to->space);
    }

    /*
     * Special-context injection (interrupt/signal/single-task ipc hijack)
     * targets the proc's MAIN context only - those mechanisms saved the
     * main context's state and must resume exactly there. Threads are
     * independent contexts: a multi_task ipc pool worker gets its handler
     * context bound directly by ipc_pool_bind_locked() before the switch,
     * so a thread's saved ctx must be loaded untouched, never rewritten.
     */
    /*
     * Each branch needs its handler stack before it touches the frame. The
     * senders allocate it up front (proc_inject_stack_ready), so a miss
     * here means memory ran out in between: the request is left queued and
     * `to` resumes its own context; the next switch-in retries and the
     * interrupt/ipc watchdogs reclaim a request that never gets its stack.
     */
    if(to->info.type == TASK_TYPE_PROC) {
        if (to->space->interrupt.state == INTR_STATE_START) {																				// have irq request to handle
            if(!proc_inject_stack_ready(to, &to->space->interrupt.stack))
                goto proc_switch_done;
            to->space->interrupt.state = INTR_STATE_WORKING; // clear irq request mask
            memcpy(&to->space->interrupt.saved_state.ctx, &to->ctx, sizeof(context_t)); // save "to" context to irq ctx, will restore after irq done.
            /* the handler has a reply slot of its own (proc_cur_ipc_res), so
             * the one underneath stays put; drop what a handler that never
             * finished may have left in it */
            proc_ipc_res_snapshot_clear(&to->space->interrupt.ipc_res);
            to->ctx.gpr[0] = to->space->interrupt.interrupt;
            to->ctx.gpr[1] = to->space->interrupt.data;
            to->ctx.pc = to->ctx.lr = to->space->interrupt.entry;
            to->ctx.sp = ALIGN_DOWN(to->space->interrupt.stack + THREAD_STACK_PAGES * PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
        }
        else if (to->space->signal.do_switch) {																			 // have signal request to handle
            if(!proc_inject_stack_ready(to, &to->space->signal.stack))
                goto proc_switch_done;
            /*
             * A KILL that preempts a handler still in progress keeps the
             * scene saved for that handler: to->ctx is the handler's own
             * frame now, not the context SYS_SIGNAL_END has to go back to.
             */
            if(!to->space->signal.working) {
                memcpy(&to->space->signal.saved_state.ctx, &to->ctx, sizeof(context_t)); // save "to" context to ipc ctx, will restore after ipc done.
                proc_ipc_res_park(to, &to->space->signal.saved_state, &to->space->signal.saved_ipc_res);
            }
            to->space->signal.working = true;
            to->ctx.gpr[0] = to->space->signal.sig_no;
            to->ctx.pc = to->ctx.lr = to->space->signal.entry;
            to->ctx.sp = ALIGN_DOWN(to->space->signal.stack + THREAD_STACK_PAGES * PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
            to->space->signal.do_switch = false; // clear ipc request mask
        }
        else if (to->space->ipc_server.do_switch) { // have ipc request to handle
            ipc_task_t *ipc = proc_ipc_get_task(to);
            if(ipc == NULL) {
                to->space->ipc_server.do_switch = false;
                goto proc_switch_done;
            }
            if(!proc_inject_stack_ready(to, &to->space->ipc_server.stack))
                goto proc_switch_done;
            memcpy(&to->space->ipc_server.saved_state.ctx, &to->ctx, sizeof(context_t)); // save "to" context to ipc ctx, will restore after ipc done.
            proc_ipc_res_park(to, &to->space->ipc_server.saved_state, &to->space->ipc_server.saved_ipc_res);
            to->space->ipc_server.working = true;
            to->ctx.gpr[0] = ipc->uid;
            to->ctx.gpr[1] = to->space->ipc_server.extra_data;
            to->ctx.pc = to->ctx.lr = to->space->ipc_server.entry;
            to->ctx.sp = ALIGN_DOWN(to->space->ipc_server.stack + THREAD_STACK_PAGES * PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
            to->space->ipc_server.do_switch = false; // clear ipc request mask
        }
    }

proc_switch_done:

    /* Context switch is a quiescent state: the outgoing context is fully
     * saved and no RCU read section spans the switch (kernel/rcu.h). */
    rcu_qs_report();

    if(cproc != to && cproc != NULL &&
            cproc->info.state != UNUSED &&
            cproc != _cpu_cores[cproc->info.core].idle_proc) {
            //halt proc can't be pushed into ready queue, can't be scheduled.
        if(cproc->info.state == RUNNING) {
            /* A consumed early wake can leave the current task queued even
             * though proc_block_by() kept it running. Requeue it only once. */
            proc_queue_remove_all(cproc);
            cproc->info.state = READY;
            if(quick || funded_slice(cproc))
                queue_link_head(&_ready_queue[cproc->info.core], &cproc->ready_item, cproc);
            else
                queue_link(&_ready_queue[cproc->info.core], &cproc->ready_item, cproc);
        }	
    }

    /* Any resume (including signal injection) consumes the saved trap frame. */
    if(to->mb_posted) {
        uint64_t now = mailbox_clock();
        unsigned core = to->info.core;
        unsigned stage = to->mb_direction;
        if(!to->mb_drained) {
            mailbox_trace(core, stage, to->mb_posted, now);
        } else {
            mailbox_trace(core, stage + 1, to->mb_drained, now);
        }
        to->mb_posted = to->mb_drained = 0;
    }
    if(to->mb_frame == EWOK_MB_REG_RECV && to->mb_donors &&
            to->mb_donors->dispatched && !to->mb_donors->service_start)
        to->mb_donors->service_start = mailbox_clock();
    to->mb_frame = 0;
    to->info.state = RUNNING;
    proc_track_priority_update(to);
    if(cproc != to)
        set_current_proc(to);
#ifndef PROC_TLS_BASE_DISABLE
    /*
     * Both sides are under the proc lock and interrupts cannot preempt the
     * rest of the switch (the frame copy below depends on that too), so the
     * outgoing value is stashed and the incoming one installed as a pair:
     * whichever task the handler erets into finds its own thread_locals.
     */
    if(cproc != NULL)
        cproc->tls_base = arch_proc_tls_base_read();
    arch_proc_tls_base_write(to->tls_base);
#endif
#ifdef ARCH_FPU_STATE_SIZE
    /*
     * Load the incoming proc's x87/SSE image before returning to user code.
     * Paired with the fxsave above; both run under the proc lock with the
     * frame copy below, and nothing between here and iretq touches xmm.
     */
    arch_fpu_restore(to->ctx.fpu);
#endif
    memcpy(ctx, &to->ctx, sizeof(context_t));
    proc_lock_leave();
}

static inline void proc_unmap_shms(proc_t *proc) {
    int32_t i;
    for(i=0; i<SHM_MAX; i++) {
        int32_t shm = proc->space->shms[i];
        if(shm > 0) {
            shm_proc_unmap_by_id(proc, shm, true);
        }
    }
}

/* The ready link is embedded in the proc_t, so a task is on at most one
 * ready queue - whichever core it was queued for - and exactly once. */
static inline void proc_queue_remove_all(proc_t* proc) {
    queue_unlink(&proc->ready_item);
}

static inline void proc_ready_with_order(proc_t* proc, bool push_head) {
    proc_lock_enter();
    if(proc == NULL) {
        proc_lock_leave();
        return;
    }

    proc->info.state = READY;
    proc_track_priority_update(proc);
    /* Boost only at wakeup, never repeatedly on timeslice expiry. */
    if((proc->mb_boosted || funded_slice(proc)) && !queue_linked_on(&proc->ready_item, &_ready_queue[proc->info.core]))
        push_head = true;

#ifdef __x86_64__
    if(proc->priority_count == 0)
        proc->priority_count = proc->mb_boosted ? proc->mb_priority : proc->info.priority;

    proc_queue_remove_all(proc);
    if(push_head)
        queue_link_head(&_ready_queue[proc->info.core], &proc->ready_item, proc);
    else
        queue_link(&_ready_queue[proc->info.core], &proc->ready_item, proc);
#else
    if(proc->priority_count == 0)
        proc->priority_count = proc->mb_boosted ? proc->mb_priority : proc->info.priority;

    queue_t* ready_queue = &_ready_queue[proc->info.core];
    if(queue_linked_on(&proc->ready_item, ready_queue) &&
            (!push_head || ready_queue->head == &proc->ready_item)) {
        proc_lock_leave();
        /*
         * Already queued - still kick the target core: if the IPI of the
         * original enqueue was consumed by a handler pass that ran before
         * the enqueue became visible, this re-kick heals the wedge.
         */
        proc_kick_ready_core(proc);
        return;
    }

    /* linking moves the item: off another core's queue, or up to the head */
    if(push_head)
        queue_link_head(ready_queue, &proc->ready_item, proc);
    else
        queue_link(ready_queue, &proc->ready_item, proc);
#endif
    proc_lock_leave();
    /*
     * A proc made ready on a remote core must force that core to reschedule:
     * secondary cores have no timer tick of their own and only leave the
     * idle halt loop when an IPI arrives. Every enqueue path funnels through
     * here (fork ready, sleep-expiry renew, priority requeue, ipc/interrupt
     * restores), so this is the single point that can guarantee delivery -
     * without it a remote wakeup silently starves (e.g. vfsd pipe pipelines
     * wedge with the child READY in a sleeping core's queue).
     */
    proc_kick_ready_core(proc);
}

void proc_ready(proc_t* proc) {
    proc_ready_with_order(proc, false);
}

proc_t* proc_get_core_ready(uint32_t core_id) {
    proc_lock_enter();
    queue_item_t* head = _ready_queue[core_id].head;
    proc_t* ready = (head != NULL) ? (proc_t*)head->data : NULL;
    proc_lock_leave();
    return ready;
}

bool proc_have_ready_task(uint32_t core) {
    proc_lock_enter();
    if(core >= CPU_MAX_CORES || core >= _sys_info.cores) {
        proc_lock_leave();
        return false;
    }
    bool ready = !queue_is_empty(&_ready_queue[core]) || !queue_is_empty(&_mail_inbox[core]);
    proc_lock_leave();
    return ready;
}

#if defined(__aarch64__) && defined(KERNEL_SMP)
static mailbox_age_t mailbox_age[CPU_MAX_CORES];

/* proc_lock held. Look only when a previous drain suggests a contender.
 * Never bypass an interrupt, funded/boosted task, or earlier mailbox wake.
 * Reorder before selection so the normal per-process cap still applies. */
static void age_mailbox_locked(unsigned core) {
    queue_t* q = &_ready_queue[core];
    mailbox_age_t* age = &mailbox_age[core];
    if(!mailbox_age_check(age, q->num)) return;
    unsigned best = ~0u, left = MAILBOX_LOOKAHEAD;
    for(queue_item_t* it = q->head; it && left; it = it->next, left--) {
        proc_t* p = it->data;
        if(p->info.state != READY || !p->space || p->mb_boosted ||
                p->space->interrupt.state == INTR_STATE_START || funded_slice(p))
            return;
        if(p->mb_posted) {
            if(it == q->head || !p->mb_drained || p->mb_urgent) return;
            uint64_t hz;
            __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
            if(mailbox_age_promote(age, p->info.priority, best, p->mb_posted,
                                   mailbox_clock(), hz))
                queue_link_head(q, &p->ready_item, p);
            return;
        }
        if(p->info.priority < best) best = p->info.priority;
    }
}
#endif

/* Max concurrently RUNNING threads of one process across cores; keeps a
 * multi-threaded compute process from monopolizing every core. */
#define PROC_RUN_CAP 2
static inline bool below_run_cap(proc_t* next, uint32_t core) {
    /* refs counts additional threads, not the owner. A switch replaces
     * the task on this core, so only other CPUs consume slots here. */
    if(!next->space || next->space->refs < PROC_RUN_CAP ||
            _sys_info.cores <= PROC_RUN_CAP || next->is_core_idle_proc)
        return true;
    uint64_t owner = proc_process_id(next);
    uint32_t run = 0;
    for(uint32_t c = 0; c < _sys_info.cores; c++) {
        if(c == core) continue;
        proc_t* t = get_current_core_proc(c);
        if(t && t->info.state == RUNNING && !t->is_core_idle_proc &&
                proc_process_id(t) == owner && ++run >= PROC_RUN_CAP)
            return false;
    }
    return true;
}

proc_t* proc_get_next_ready(void) {
    proc_lock_enter();
    uint32_t core_id = get_core_id();
    if(_mail_inbox[core_id].head) drain_mailbox_locked(core_id);
#if defined(__aarch64__) && defined(KERNEL_SMP)
    age_mailbox_locked(core_id);
#endif
    queue_t* q = &_ready_queue[core_id];
    proc_t* next = NULL;
    /* Inspect each initial entry at most once. Leave unexamined entries
     * queued when the scan budget expires, including the 65th candidate. */
    for(uint32_t left = q->num < 64 ? q->num : 64; left; --left) {
        proc_t* candidate = queue_pop(q);
        if(candidate->info.state != READY && candidate->info.state != RUNNING)
            continue;
        if(below_run_cap(candidate, core_id)) {
            next = candidate;
            break;
        }
        queue_link(q, &candidate->ready_item, candidate);
    }
    if(!next) {
        proc_t* current = get_current_proc();
        if(current && current->info.state == RUNNING &&
                current != _cpu_cores[core_id].idle_proc &&
                below_run_cap(current, core_id))
            next = current;
    }
    proc_lock_leave();
    return next;
}

static inline void proc_unready_locked(proc_t* proc, int32_t state) {
    /* No ready-queue pointer may survive a block or task teardown. */
    proc_queue_remove_all(proc);
    proc_untrack_priority_update(proc);
    proc->info.state = state;
}

/* Both tasks and the register rendezvous have been checked under proc_lock.
 * The caller is already committed: a later wake can only collect its ticket. */
void proc_mailbox_handoff(context_t* ctx, proc_t* caller, proc_t* receiver) {
    caller->block_by = 0;
    caller->sleep_counter = 0;
    proc_unready_locked(caller, BLOCK);
    proc_account_pause_current();
    proc_switch_multi_core(ctx, receiver, caller->info.core);
}

/* Park a fork parent/child on the clone token until the core daemon
 * finishes cloning and wakes them with that same token. Generic edges
 * only latch (see proc_wakeup_by), so a stray IPC/signal wake cannot
 * release the pair before their userspace metadata / fd table exist. */
void proc_park_clone(proc_t* proc, uint32_t token) {
    proc_lock_enter();
    proc->block_by = token;
    proc->sleep_counter = 0;
    proc_unready_locked(proc, BLOCK);
    proc_lock_leave();
}

static inline void proc_unready(proc_t* proc, int32_t state) {
    proc_lock_enter();
    proc_unready_locked(proc, state);
    proc_lock_leave();
}

static void proc_wakeup_waiting(int32_t pid) {
    int32_t i;
    for (i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t *proc = _task_table[i];
        if (proc != NULL && proc->info.state == WAIT && proc->info.wait_for == pid) {
            proc->info.wait_for = -1;
#ifdef __x86_64__
            proc_ready_with_order(proc, true);
#else
            proc_ready(proc);
#endif
        }
    }
}

static inline void proc_update_vsyscall(proc_t* proc) {
    if(_kernel_info.vsyscall_info == NULL || proc == NULL || proc->info.pid < 0 ||
            proc->info.pid >= (int32_t)_kernel_config.max_task_num)
        return;

    _kernel_info.vsyscall_info->proc_info[proc->info.pid].father_pid = proc->info.father_pid;
    _kernel_info.vsyscall_info->proc_info[proc->info.pid].uuid = proc->info.uuid;
    _kernel_info.vsyscall_info->proc_info[proc->info.pid].type = proc->info.type;
}

static void proc_terminate_thread_tree(context_t* ctx, proc_t* t);

static void proc_terminate(context_t* ctx, proc_t* proc) {
    if(proc->info.state == ZOMBIE || proc->info.state == UNUSED)
        return;
    proc_unready(proc, ZOMBIE);
    proc->zombie_since_usec = proc_account_now_usec();
    /*
     * Ended from another core, the task is still on its cpu - in user mode,
     * or waiting for the kernel lock. Get it off now instead of at its next
     * tick; until it has left, the reaper keeps its hands off it
     * (proc_can_reap_locked).
     */
    if(proc_frame_live(proc))
        proc_kick_ready_core(proc);
    proc_untrack_interrupt_timeout(proc);
    proc_untrack_ipc_timeout(proc);
    /*
     * Every task pid may own a cloned VFS fd table. If a thread is terminated
     * by the kernel before user-mode cleanup runs, vfsd still needs an exit
     * event to release those descriptors; otherwise device refs (for example
     * netd socket tasks) can stay pinned forever.
     */
    kev_proc_exit(proc);

    /*
     * Unlink this task's embedded ipc_wait_item from whatever server wait
     * queue it is on, for EVERY task type. Threads (netd per-task workers,
     * sshd's sftp thread) block in ipc_call waits too and are killed here
     * while still queued (e.g. their father proc terminating them above);
     * skipping this for non-PROC tasks leaves a dangling item inside the
     * server's wait list after proc_funeral() kfrees the proc_t, corrupting
     * the list and stranding every later waiter of that server (vfsd).
     */
    mailbox_cleanup(proc, proc->info.type == TASK_TYPE_PROC);
    proc_ipc_cancel_wait(proc);

    if(proc->info.type == TASK_TYPE_PROC) {
        semaphore_clear(proc->info.pid);
        /*
         * semaphore_clear() only resets semaphores this proc CREATED. The
         * main task can also occupy - or sit in the wait queue of, with a
         * granted-but-uncollected permit - a semaphore created by ANOTHER
         * proc; threads get the same recovery in their branch below, and
         * without it here a dying proc leaks that permit and leaves the
         * lock occupied forever.
         */
        semaphore_clear_occupied(proc->info.pid);
        int32_t i;
        for (i = 0; i < _kernel_config.max_task_num; i++) {
            proc_t *p = _task_table[i];
            if(p != NULL) {
                /* nobody is left to wait for what this proc forked; the pid
                   may be handed to an unrelated task later */
                if(p->wait_owner_pid == proc->info.pid)
                    p->wait_owner_pid = -1;
                /*terminate forked from this proc*/
                if(p->info.father_pid == proc->info.pid) { //terminate forked children, skip reloaded ones
                    if(p->info.type == TASK_TYPE_PROC) {
                        proc_signal_send(ctx, p, SYS_SIG_STOP, false);
                    }
                    else
                        /*
                         * Terminate a child THREAD with proc_terminate, NOT
                         * proc_exit. proc_exit ends in schedule(ctx), which
                         * would context-switch in the middle of this loop -
                         * once per child - leaving the remaining children and
                         * the parent's own ipc/irq teardown below running
                         * against an already-switched-away ctx (and on SMP a
                         * child RUNNING on another core makes a schedule on
                         * THIS core meaningless). proc_terminate only marks
                         * the child ZOMBIE and does its per-task cleanup; the
                         * single schedule() at the end of the outer proc_exit
                         * switches away once, after the whole scene is torn
                         * down. The child's stack/space refs are released by
                         * its proc_funeral once it is reaped.
                         */
                        proc_terminate_thread_tree(ctx, p);
                }
            }
        }

        /*free all ipc context*/
        proc_ipc_clear(proc);
        proc_ipc_wakeup_all(proc);
        proc_interrupt_wakeup_all(proc);
    
        if(proc->space != NULL && proc->space->interrupt.state != INTR_STATE_IDLE) {
            proc->space->interrupt.state = INTR_STATE_IDLE;
        }
        /*
         * The lines this proc served have nobody behind them now: drop the
         * registrations and leave the lines masked (a restarted driver
         * unmasks its line when it registers again). They used to be left
         * registered and, if the proc died inside its handler, unmasked -
         * the next edge then found no owner, and a level irq nobody
         * acknowledges re-enters the kernel forever.
         */
        interrupt_release(proc);
        /* Keep waitpid() ownership until the bounded zombie grace expires. */
    }
    else if(proc->info.type == TASK_TYPE_THREAD) {
        /*
         * A multi_task IPC worker dying before SYS_IPC_END (exit, kill,
         * fatal fault) must release its request: reset the client's reply
         * slot and free the task slot, otherwise the client waits until
         * its own timeout. owner may already be a zombie when the whole
         * server proc is being torn down - its own terminate path clears
         * the slots, so skip in that case.
         */
        if(proc->ipc_task != NULL) {
            proc_t* owner = proc_get_proc(proc);
            if(owner != NULL && owner->space != NULL &&
                    owner->space->ipc_server.multi_task) {
                proc_ipc_task_abort(owner, proc->ipc_task);
            }
            proc->ipc_task = NULL;
        }
        /*
         * Release any kernel semaphore this thread still holds. Semaphore
         * occupancy is per-task and semaphore_clear() only runs for a
         * dying PROC, so a thread terminated mid critical section (fatal
         * fault, kill) would otherwise leave the lock OCCUPIED forever
         * and wedge every other thread of the surviving proc (malloc
         * global lock, rwlock internals, driver queues) in
         * semaphore_enter().
         */
        semaphore_clear_occupied(proc->info.pid);
        proc->info.father_pid = 0;
    }
    proc_wakeup_waiting(proc->info.pid);

    proc->info.uuid = 0;
    proc_update_vsyscall(proc);
}

/*
 * Terminate a child THREAD and, recursively, every thread it created.
 * proc_terminate()'s PROC branch only walks DIRECT children; a worker thread
 * spawned by another worker thread (father_pid == the creating thread, not the
 * main proc) would otherwise survive its parent's death as an orphan, keeping
 * the shared address space (and its whole heap) alive forever. Recursing here
 * tears the entire thread subtree down with the owning process. Safe against
 * cycles: proc_terminate() marks the task ZOMBIE up front and returns early on
 * re-entry, and a child's father_pid still equals this task's pid after the
 * parent is zombied (only the parent's OWN father_pid is cleared).
 */
static void proc_terminate_thread_tree(context_t* ctx, proc_t* t) {
    proc_terminate(ctx, t);
    int32_t i;
    for (i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* p = _task_table[i];
        if(p != NULL && p->info.type == TASK_TYPE_THREAD &&
                p->info.father_pid == t->info.pid)
            proc_terminate_thread_tree(ctx, p);
    }
}

static inline int32_t proc_init_user_stack(proc_t* proc) {
    if(proc->info.type == TASK_TYPE_THREAD) {
        proc->thread_stack_base = thread_stack_alloc(proc);
        return proc->thread_stack_base != 0 ? 0 : -1;
    }
    else {
        ewokos_addr_t base =  proc_get_user_stack_base(proc);
        uint32_t pages = proc_get_user_stack_pages(proc);
        return map_stack(proc, proc->space->user_stack, base, pages, pages);
    }
}

static inline void proc_free_user_stack(proc_t* proc) {
    /*free user_stack*/
    if(proc->info.type == TASK_TYPE_THREAD) {
        if(proc->thread_stack_base != 0) {
            thread_stack_free(proc, proc->thread_stack_base);
        }
    }
    else {
        ewokos_addr_t base = proc_get_user_stack_base(proc);
        uint32_t pages = proc_get_user_stack_pages(proc);
        unmap_stack(proc, proc->space->user_stack, base, pages);
    }
}

static void proc_funeral_dump_target(const char* stage, proc_t* current, proc_t* target) {
    if(target == NULL) {
        printf("proc_funeral[%s]: target=null\n", stage);
        return;
    }

    printf("proc_funeral[%s]: current(pid=%d cmd=%s) target(pid=%d type=%d state=%d cmd=%s)\n",
            stage,
            current ? current->info.pid : -1,
            current ? current->info.cmd : "<none>",
            target->info.pid,
            target->info.type,
            target->info.state,
            target->info.cmd);
}

static void proc_funeral_dump_space(const char* stage, proc_space_t* space) {
    if(space == NULL) {
        printf("proc_funeral[%s]: space=null\n", stage);
        return;
    }

    printf("proc_funeral[%s]: asid=%d refs=%d heap=%x malloc=%x shm0=%d\n",
            stage,
            space->asid,
            space->refs,
            space->heap_size,
            space->malloc_base,
            space->shms[0]);
}

/*
 * A worker thread was just buried and its thread stack slot freed. Wake
 * callers blocked in multi_task ipc on the space owner so they can retry
 * spawning their worker right away instead of waiting for a later wake
 * edge. The owner PROC is guaranteed still present: a proc's funeral is
 * deferred while space->refs > 0, and this very funeral only just
 * dropped that ref.
 */
static void proc_wake_thread_stack_waiters(proc_space_t* space) {
    for(int32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* p = _task_table[i];
        if(p == NULL || p->space != space || p->info.type != TASK_TYPE_PROC)
            continue;
        if(p->space->ipc_server.multi_task)
            proc_ipc_wakeup(p);
        return;
    }
}

/*
 * The task is gone from the task table. Its proc_t stays behind while the
 * core proc has not taken the task's events yet; kev_pop() frees it then.
 * Either way the final kfree rides an RCU grace period: a lockless reader
 * that loaded the slot before it went NULL may still be dereferencing it.
 */
static void proc_rcu_free(rcu_head_t* head) {
    proc_t* proc = (proc_t*)((char*)head - offsetof(proc_t, rcu));
    kfree(proc);
}

static void proc_space_rcu_free(rcu_head_t* head) {
    proc_space_t* space = (proc_space_t*)((char*)head - offsetof(proc_space_t, rcu));
    kfree(space);
}

static inline void proc_free_struct(proc_t* proc) {
    if(!kev_proc_keep(proc))
        call_rcu(&proc->rcu, proc_rcu_free);
}

void proc_funeral(proc_t* proc) {
    proc_t* cproc = get_current_proc();
    proc_space_t* space;
    if(cproc == NULL || cproc == proc || proc->info.state == UNUSED)
        return;
    /* every exit below either frees the proc_t or leaves a zombie behind */
    proc_unlink_queues(proc);
    space = proc->space;
    if(space == NULL) {
        proc_funeral_dump_target("space-null", cproc, proc);
        rcu_assign_pointer(_task_table[proc->info.pid], NULL);
        proc_free_struct(proc);
        return;
    }
    if(proc->info.type == TASK_TYPE_PROC) {
        if(space->refs > 0) //keep it still got child thread running.
            return;
    }
    else {
        if(space->refs > 0)
            space->refs--;
    }

    if(space->vm == NULL) {
        proc_funeral_dump_target("vm-null", cproc, proc);
        proc_funeral_dump_space("vm-null", space);
        rcu_assign_pointer(_task_table[proc->info.pid], NULL);
        proc_free_struct(proc);
        return;
    }

    if(proc->info.type == TASK_TYPE_PROC && space->vm == NULL) {
        proc_funeral_dump_target("vm-null", cproc, proc);
        proc_funeral_dump_space("vm-null", space);
        rcu_assign_pointer(_task_table[proc->info.pid], NULL);
        proc_free_struct(proc);
        return;
    }

    bool freed_thread_stack =
        (proc->info.type == TASK_TYPE_THREAD && proc->thread_stack_base != 0);
    proc_space_activate(space);
    dma_release(proc->info.pid);
    proc_free_user_stack(proc);

    if(proc->info.type == TASK_TYPE_PROC) {
        /*free proc heap*/
        proc_shrink_mem(proc, space->heap_size / PAGE_SIZE);

        /*
         * free the anonymous mapping window's backing pages. free_page_tables()
         * below frees the page tables but not the pages they point at, so
         * without this every object a process still had dlopen()'d at exit
         * would leak its physical pages for the rest of the boot.
         */
#if DL_WINDOW_SLOTS > 0
        ipc_buffer_release_all(space);
        dl_window_release(space);
#endif

        /*
         * Release every kmalloc_vm block still mapped into this space:
         * the interrupt/signal/ipc handler stacks and the fork-inherited
         * thread stack copy (proc_clone_thread_stack). Live threads were
         * terminated above and freed their own stacks, so nothing here is
         * still in use. Must run before free_page_tables(), which frees
         * the tables but not the pages they point at.
         */
        kmalloc_vm_release(space->vm);

        /*unmap share mems*/
        proc_unmap_shms(proc);

        /*
         * Reap shm segments this proc created via shm_get(IPC_CREAT) but
         * never attached: proc_unmap_shms only walks space->shms[], so an
         * unattached segment with refs==0 is invisible to that sweep and
         * would otherwise leak a VA window slot and its
         * physical run until reboot. Runs after the attached sweep so segments
         * whose refs just dropped to zero have already been freed.
         */
        shm_release_orphans(proc->info.pid);

        /*
         * Reclaim raw physically-contiguous runs this proc claimed via
         * SYS_ALLOC_PHY_CONTIG but never freed. The page allocator records no
         * owner, so without this sweep the runs (and their registry nodes)
         * would leak until reboot. The user mappings of them die with the
         * space when free_page_tables() runs below.
         */
        phy_contig_release_owner(proc->info.pid);

        proc_space_activate(cproc->space);
        /*
         * The ASID goes back to the id allocator below; drop any
         * walk-cache/TLB entry still tagged with it before the table pages
         * are freed and reused, so the next owner of this id never
         * resolves through them.
         */
        if(space->asid != 0)
            flush_tlb_asid(space->asid);
        free_page_tables(space->vm);
        vm_root_free(space->vm_run, space->vm_run_pages);
        asid_free(space->asid);

        if(space->ipc_server.pool != NULL)
            kfree(space->ipc_server.pool);
        proto_release(&proc->ipc_res.data);
        for(int i = 0; i < IPC_CTX_MAX; i++)
            proto_release(&space->ipc_server.tasks[i].arg_ret);
        proc_ipc_res_snapshot_release(&space->signal.saved_ipc_res);
        proc_ipc_res_snapshot_release(&space->ipc_server.saved_ipc_res);
        proc_ipc_res_snapshot_release(&space->interrupt.saved_ipc_res);
        proto_release(&space->interrupt.ipc_res.data);
        /* Same grace period as the proc_t itself: a lockless reader holding
         * an old proc pointer may still walk proc->space. */
        call_rcu(&space->rcu, proc_space_rcu_free);
        proc->space = NULL;
    }
    else {
        /*
         * Threads share their owner's space. Return the per-thread stack
         * (ipc pool workers, pthreads) here or every terminated thread
         * leaks its kmalloc_vm block and pages for the lifetime of the
         * owner. Paths that already released the stack cleared
         * thread_stack_base, so this is a no-op for them. The space's vm
         * is still the active translation table.
         */
        if(proc->thread_stack_base != 0) {
            thread_stack_free(proc, proc->thread_stack_base);
            proc->thread_stack_base = 0;
        }
        /*
         * Reap shm segments THIS thread created via shm_get(IPC_CREAT) but
         * never attached (refs <= 0). Such an orphan is invisible to the
         * owner proc's proc_unmap_shms / shm_release_orphans sweep, which is
         * keyed on the PROC's pid - not the thread's - so without this a
         * thread-owned orphan leaks its VA window slot and its
         * physical run until reboot. Symmetric with the TASK_TYPE_PROC path
         * above and safe: refs <= 0 means no vm maps the segment.
         */
        shm_release_orphans(proc->info.pid);
        proc_space_activate(cproc->space);
        /*
         * This thread's stack slot only just became reusable; let multi_task
         * ipc callers blocked on the owner retry their worker spawn at once
         * instead of sitting until the next ipc completion wakes them.
         */
        if(freed_thread_stack)
            proc_wake_thread_stack_waiters(space);
    }

    /* drop every capability before the slot leaves the task table */
    cap_cnode_init(&proc->cnode);
    rcu_assign_pointer(_task_table[proc->info.pid], NULL);
    proc_free_struct(proc);
}

static inline bool proc_can_reap_locked(proc_t* proc) {
    if(proc == NULL || proc->info.state != ZOMBIE)
        return false;
    if(proc->info.type == TASK_TYPE_PROC &&
            proc->space != NULL &&
            proc->space->refs > 0) {
        return false;
    }
    /*
     * Ended from another core and not switched out yet: that core still
     * runs on this task's stack and translation table. Burying it now frees
     * both under a running cpu, and the table pages are handed to somebody
     * else while that cpu still walks them. It leaves at its next kernel
     * entry (proc_terminate kicked it); the next sweep takes it.
     */
    if(proc_frame_live(proc))
        return false;
    return true;
}

static proc_t* proc_take_zombie_by_pid(int32_t pid) {
    proc_t* proc = NULL;

    if(pid < 0 || pid >= _kernel_config.max_task_num)
        return NULL;

    proc_lock_enter();
    proc = _task_table[pid];
    if(proc_can_reap_locked(proc)) {
        rcu_assign_pointer(_task_table[pid], NULL);
    }
    else {
        proc = NULL;
    }
    proc_lock_leave();
    return proc;
}

static proc_t* proc_take_next_zombie(bool force) {
    proc_t* proc = NULL;

    proc_lock_enter();
    for(int32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* candidate = _task_table[i];
        if(!proc_can_reap_locked(candidate))
            continue;
        if(candidate->info.type == TASK_TYPE_PROC &&
                candidate->info.father_pid > 0 &&
                candidate->info.father_pid < _kernel_config.max_task_num) {
            proc_t *parent = _task_table[candidate->info.father_pid];
            if(!force && parent != NULL && parent->info.state != UNUSED &&
                    parent->info.state != ZOMBIE &&
                    proc_account_now_usec() - candidate->zombie_since_usec < ZOMBIE_TIMEOUT)
                continue;
        }
        proc = candidate;
        rcu_assign_pointer(_task_table[i], NULL);
        break;
    }
    proc_lock_leave();
    return proc;
}

void proc_zombie_funeral(bool force) {
    proc_t* proc = NULL;
    /*
     * proc_funeral() needs a live current task to come back to and does
     * nothing without one - which is the case on a core whose current task
     * was ended from another core and has not been switched out yet. The
     * zombies taken below are already out of the task table by then, so
     * every one of them would be lost with its whole address space. Leave
     * them for the next sweep.
     */
    if(get_current_proc() == NULL)
        return;
    while((proc = proc_take_next_zombie(force)) != NULL) {
        proc_funeral(proc);
    }
    /* Drive deferred frees (proc_t/space) once every core has passed a
     * quiescent state; also kicks tickless cores lagging behind. */
    rcu_advance();
}

static inline void proc_kick_ready_core(proc_t* proc) {
#ifdef KERNEL_SMP
    if(proc == NULL)
        return;
    if(_cpu_cores[proc->info.core].actived &&
            proc->info.core != get_core_id()) {
        _cpu_cores[proc->info.core].need_resched = 1;
        __sync_synchronize();
        ipi_send(proc->info.core);
    }
#else
    (void)proc;
#endif
}

/* proc_free frees all resources allocated by proc. */
void proc_exit(context_t* ctx, proc_t *proc, int32_t res) {
    /*
     * The abort handlers (undef/prefetch/data and aarch64 sync) reach this
     * through proc_get_proc(cproc), which returns NULL when the faulting task
     * is a thread whose owner proc has ALREADY died - proc_get() filters out
     * ZOMBIE/UNUSED, so the father walk ends at NULL. Dereferencing that NULL
     * (proc->info.state below) used to crash the kernel from inside the very
     * handler that was trying to recover, turning a survivable user fault into
     * a dead system. Fall back to the current task so the faulting context is
     * still torn down, and never touch proc before the NULL check. If even the
     * current task is gone, just schedule away from the faulted context.
     */
    if(proc == NULL)
        proc = get_current_proc();
    if(proc != NULL && proc->info.state != UNUSED && proc->info.state != ZOMBIE) {
        proc->exit_code = res;
        proc_terminate(ctx, proc);
    }
    schedule(ctx);
}

void* proc_malloc(proc_t* proc, int64_t size) {
    int64_t delta;
    ewokos_addr_t size_abs;
    ewokos_addr_t pages;

    if(proc == NULL || proc->space == NULL)
        return NULL;

    /*
     * size is a raw user value. The break may neither drop below the loaded
     * image (that would unmap the program and leave heap_size under
     * malloc_base) nor climb into the windows above the heap; both ends are
     * checked before heap_used moves, in arithmetic that cannot wrap.
     */
    int64_t limit = (int64_t)DL_WINDOW_BASE;
    if(size > limit || size < -limit)
        return NULL;
    int64_t used = (int64_t)proc->space->heap_used + size;
    if(used < (int64_t)proc->space->malloc_base || used > limit)
        return NULL;

    proc->space->heap_used = (ewokos_addr_t)used;
    delta = (int64_t)proc->space->heap_used - (int64_t)proc->space->heap_size;

    if(delta == 0)
        return (void*)proc->space->malloc_base;

    uint8_t shrink = 0;
    if(delta < 0) {
        shrink = 1;
        size_abs = (ewokos_addr_t)(-delta);
        size_abs = ALIGN_DOWN(size_abs, PAGE_SIZE);
    }
    else {
        size_abs = ALIGN_UP((ewokos_addr_t)delta, PAGE_SIZE);
    }

    pages = size_abs / PAGE_SIZE;
    if(pages == 0)
        return (void*)proc->space->malloc_base;

    if(shrink != 0) {
        if(!arch_proc_heap_shrink_enabled())
            return (void *)proc->space->malloc_base;
        ewokos_addr_t max_pages = (proc->space->heap_size -
                                   proc->space->malloc_base) / PAGE_SIZE;
        if(pages > max_pages)
            pages = max_pages;
        if(pages == 0)
            return (void *)proc->space->malloc_base;
        proc_shrink_mem(proc, (int32_t)pages);
    }
    else {
        //printf("kproc expand pages: %d, size: %d\n", pages, size);
        if(pages > 0x7fffffffu ||
                proc_expand_mem(proc, (int32_t)pages) != 0) {
            /*
             * Expand failed: the caller receives no memory, so the kernel
             * side break (heap_used) must not move either. Leaving it
             * inflated would make every later malloc compute a bogus huge
             * delta, try to expand again and fail - permanently bricking
             * the process's heap off one transient OOM.
             */
            proc->space->heap_used -= size;
            return NULL;
        }
    }
    return (void*)proc->space->malloc_base;
}

ewokos_addr_t proc_msize(proc_t* proc) {
    if(proc == NULL || proc->space == NULL ||
            proc->space->heap_size < proc->space->malloc_base)
        return 0;
    return proc->space->heap_size - proc->space->malloc_base;
}

void proc_free(proc_t* proc) {
    ewokos_addr_t pages = proc_msize(proc) / PAGE_SIZE;
    while(pages > 0) {
        /* proc_shrink_mem counts in int32_t: a heap past 2^31 pages goes in slices */
        int32_t n = (pages > 0x7fffffffu) ? 0x7fffffff : (int32_t)pages;
        proc_shrink_mem(proc, n);
        pages -= (ewokos_addr_t)n;
    }
}

static inline void core_load_locked(uint32_t core, const proc_t* self,
        uint32_t* same_space_out, uint32_t* runnable_out, uint32_t* total_out) {
    uint32_t same_space = 0;
    uint32_t runnable = 0;
    uint32_t total = 0;
    bool track_space = (self != NULL && self->info.type == TASK_TYPE_THREAD &&
            self->space != NULL);

    for(uint32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* task = _task_table[i];
        if(task == NULL || task == self ||
                task->info.state == UNUSED || task->info.state == ZOMBIE)
            continue;
        if(task->is_core_idle_proc || task->info.core != core)
            continue;
        total++;
        if(task->info.state == CREATED || task->info.state == READY ||
                task->info.state == RUNNING)
            runnable++;
        if(track_space && task->space == self->space)
            same_space++;
    }
    *same_space_out = same_space;
    *runnable_out = runnable;
    *total_out = total;
}

static inline uint32_t core_fetch(proc_t* proc) {
    if(_sys_info.cores == 1 || proc->info.uid < 0)
        return 0;

    /*
     * Spread sibling threads of the same process 1-per-core across active
     * non-AI cores first (skipping cores reserved in core_ai_mask), then
     * prefer the core with the fewest runnable tasks, fewest total tasks,
     * and highest idle time.
     */
    uint32_t start = _use_core_id;
    if(start >= _sys_info.cores)
        start = 0;

    uint32_t ret = 0;
    uint32_t best_same = 0xffffffffU;
    uint32_t best_runnable = 0xffffffffU;
    uint32_t best_tasks = 0xffffffffU;
    uint32_t best_idle = 0;
    bool found = false;

    proc_lock_enter();
    proc_refresh_runtime_stats_internal(true, false, proc_account_now_usec());

    for(uint32_t off = 0; off < _sys_info.cores; off++) {
        uint32_t i = (start + off) % _sys_info.cores;
        if(!_cpu_cores[i].actived || _cpu_cores[i].idle_proc == NULL)
            continue;
        if((_sys_info.core_ai_mask & (1U << i)) != 0U)
            continue;

        if(_cpu_cores[i].idle_proc->info.state == CREATED) {
            _use_core_id = (i + 1) % _sys_info.cores;
            proc_lock_leave();
            return i;
        }

        uint32_t same_space = 0;
        uint32_t runnable = 0;
        uint32_t task_count = 0;
        core_load_locked(i, proc, &same_space, &runnable, &task_count);
        uint32_t idle_usec = _cpu_cores[i].idle_proc->info.run_usec;
        bool better = !found ||
                (same_space < best_same) ||
                (same_space == best_same && runnable < best_runnable) ||
                (same_space == best_same && runnable == best_runnable &&
                        task_count < best_tasks) ||
                (same_space == best_same && runnable == best_runnable &&
                        task_count == best_tasks && idle_usec > best_idle);
        if(better) {
            ret = i;
            best_same = same_space;
            best_runnable = runnable;
            best_tasks = task_count;
            best_idle = idle_usec;
            found = true;
        }
    }
    proc_lock_leave();

    if(!found)
        return 0;

    _use_core_id = (ret + 1) % _sys_info.cores;
    return ret;
}

static int32_t core_fetch_domain_locked(proc_t* proc, bool want_ai) {
    uint32_t ret = 0;
    uint32_t best_same = 0xffffffffU;
    uint32_t best_runnable = 0xffffffffU;
    uint32_t best_tasks = 0xffffffffU;
    uint32_t best_idle = 0;
    bool found = false;

    proc_refresh_runtime_stats_internal(true, false, proc_account_now_usec());

    for(uint32_t i = 0; i < _sys_info.cores; i++) {
        if(!_cpu_cores[i].actived || _cpu_cores[i].idle_proc == NULL)
            continue;
        bool is_ai = ((_sys_info.core_ai_mask & (1U << i)) != 0U);
        if(is_ai != want_ai)
            continue;

        uint32_t same_space = 0;
        uint32_t runnable = 0;
        uint32_t task_count = 0;
        core_load_locked(i, proc, &same_space, &runnable, &task_count);
        uint32_t idle_usec = _cpu_cores[i].idle_proc->info.run_usec;
        bool better = !found ||
                (same_space < best_same) ||
                (same_space == best_same && runnable < best_runnable) ||
                (same_space == best_same && runnable == best_runnable &&
                        task_count < best_tasks) ||
                (same_space == best_same && runnable == best_runnable &&
                        task_count == best_tasks && idle_usec > best_idle);
        if(better) {
            ret = i;
            best_same = same_space;
            best_runnable = runnable;
            best_tasks = task_count;
            best_idle = idle_usec;
            found = true;
        }
    }
    return found ? (int32_t)ret : -1;
}

void proc_bind_core(context_t* ctx, int32_t target) {
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->is_core_idle_proc) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        proc_lock_leave();
        return;
    }
    if(cproc->info.type == TASK_TYPE_PROC && cproc->space != NULL &&
            (cproc->space->interrupt.state == INTR_STATE_WORKING ||
             cproc->space->signal.working ||
             cproc->space->ipc_server.working)) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        proc_lock_leave();
        return;
    }

    int32_t dst = -1;
    if(target == -1) {
        dst = core_fetch_domain_locked(cproc, true);
    } else if(target == -2) {
        dst = core_fetch_domain_locked(cproc, false);
    } else if(target >= 0 && (uint32_t)target < _sys_info.cores &&
            _cpu_cores[target].actived && _cpu_cores[target].idle_proc != NULL) {
        dst = target;
    }

    if(dst < 0) {
        ctx->gpr[0] = (ewokos_addr_t)-1;
        proc_lock_leave();
        return;
    }

    uint32_t cur_core = get_core_id();
    if((uint32_t)dst == cur_core) {
        cproc->info.core = cur_core;
        ctx->gpr[0] = (ewokos_addr_t)cur_core;
        proc_lock_leave();
        return;
    }

    /* Record syscall return value before freezing cproc->ctx for migration. */
    ctx->gpr[0] = (ewokos_addr_t)(uint32_t)dst;
    memcpy(&cproc->ctx, ctx, sizeof(context_t));
#ifndef PROC_TLS_BASE_DISABLE
    cproc->tls_base = arch_proc_tls_base_read();
#endif
#ifdef ARCH_FPU_STATE_SIZE
    arch_fpu_save(cproc->ctx.fpu);
#ifdef RISCV_FPU_RVV_CTX
    if(((_sys_info.core_ai_mask >> cur_core) & 1U) !=
            ((_sys_info.core_ai_mask >> (uint32_t)dst) & 1U)) {
        /* Crossing heterogeneous RVV domains (X100 VLEN=256 <-> A100 VLEN=1024):
         * drop saved RVV registers and reset sstatus.VS to INITIAL so the
         * destination core never restores mismatched-VLEN vector state. */
        uint64_t fpu_flags = 0;
        memcpy(&fpu_flags, cproc->ctx.fpu, sizeof(fpu_flags));
        fpu_flags &= ~2ULL;
        memcpy(cproc->ctx.fpu, &fpu_flags, sizeof(fpu_flags));
        cproc->ctx.sstatus = (cproc->ctx.sstatus & ~0x0600UL) | 0x0200UL;
    }
#endif
#endif

    proc_queue_remove_all(cproc);
    set_current_proc(NULL);
    cproc->info.core = (uint32_t)dst;
    cproc->info.state = READY;
    queue_link(&_ready_queue[(uint32_t)dst], &cproc->ready_item, cproc);
    proc_lock_leave();

    proc_kick_ready_core(cproc);
    schedule(ctx);
}

static inline void core_attach(proc_t* proc) {
    proc_t* parent;

    if(proc == NULL) {
        return;
    }

    /*
    * Keep threads with their parent because they share one address space and
    * frequently synchronize with the creator. Real processes can be queued
    * onto another core safely because they are only woken after fork/clone
    * setup is finished.
    */
    /*parent = proc_get(proc->info.father_pid);
    if(parent != NULL) {
        
        if(proc->info.type != TASK_TYPE_PROC) {
            proc->info.core = parent->info.core;
            return;
        }
    }
    */

    proc->info.core = core_fetch(proc);
}

/* proc_creates allocates a new process and returns it. */
proc_t *proc_create(int32_t type, proc_t* parent) {
    int32_t index = -1;
    uint32_t i;

    for (i = 0; i < _kernel_config.max_task_num; i++) {
        int32_t at = i + _last_create_pid;
        if(at >= _kernel_config.max_task_num)
            at = at % _kernel_config.max_task_num;
        if (_task_table[at] == NULL && !kev_pid_reserved(at)) {
            index = at;
            break;
        }
    }
    if (index < 0) {
        return NULL;
    }
    _last_create_pid = index+1;

    /*
     * Build off-table and publish the slot with a release store only once
     * fully initialized: a lockless proc_get() must never see a half-built
     * proc_t (the old code stored the raw kmalloc pointer into the slot
     * before the memset). Failure paths therefore free locally and leave
     * the slot untouched.
     */
    proc_t *proc = (proc_t*)kmalloc(sizeof(proc_t));
    if(proc == NULL) /* kmalloc exhausted */
        return NULL;
    memset(proc, 0, sizeof(proc_t));
#ifdef ARCH_FPU_STATE_SIZE
    /*
     * Seed a valid clean fxsave image (FCW/MXCSR with all exceptions masked)
     * into the zeroed context so the first fxrstor of this proc does not load
     * MXCSR=0, which would unmask all six SSE exceptions and raise spurious
     * #XF. Covers normal procs, threads and the idle proc (all funnel through
     * this alloc+memset site).
     */
    arch_fpu_init(proc->ctx.fpu);
#endif
    proc->info.wait_for = -1;
    proc->info.uuid = ++_proc_uuid;
    proc->info.pid = index;
    proc->info.type = type;
    proc->info.father_pid = -1;
    proc->wait_owner_pid = -1;
    proc->info.state = CREATED;
    proto_init(&proc->ipc_res.data);
    proc->ipc_wait_item.owner = proc;

    /*
     * Capability bootstrap. Kernel-created procs (parent == NULL: init and
     * the core idle tasks) hold the root authority; a forked child inherits
     * its owner process's cnode verbatim. exec later re-bases the cnode on
     * the proc's uid (proc_cap_on_exec), so a user shell forked off a root
     * daemon still loses every cap the moment it execs its image.
     */
    proc->sid = cap_new_sid();
    if(parent != NULL) {
        proc_t* powner = proc_get_proc(parent);
        if(powner != NULL) {
            cap_cnode_copy(&proc->cnode, &powner->cnode);
            if(type == TASK_TYPE_PROC)
                proc->wait_owner_pid = powner->info.pid;
        }
        else
            proc_cap_grant_root(proc);
    }
    else {
        proc_cap_grant_root(proc);
    }

    if(type == TASK_TYPE_PROC) {
        if(proc_init_space(proc) != 0) {
            kfree(proc);
            return NULL;
        }
    }
    else {
        /* a thread lives in its creator's address space: no creator, no thread */
        if(parent == NULL || parent->space == NULL) {
            kfree(proc);
            return NULL;
        }
        proc->space = parent->space;
        proc->space->refs++;
    }

    if(parent != NULL) {
        proc->info.father_pid = parent->info.pid;
        proc->info.uid = parent->info.uid;
        proc->info.gid = parent->info.gid;
        strcpy(proc->info.cmd, parent->info.cmd);
    }

    if(proc_init_user_stack(proc) != 0) {
        if(type == TASK_TYPE_PROC) {
            if(proc->space->asid != 0)
                flush_tlb_asid(proc->space->asid);
            free_page_tables(proc->space->vm);
            vm_root_free(proc->space->vm_run, proc->space->vm_run_pages);
            asid_free(proc->space->asid);
            kfree(proc->space);
        }
        else {
            proc->space->refs--;
        }
        proto_release(&proc->ipc_res.data);
        cap_cnode_init(&proc->cnode);
        kfree(proc);
        return NULL;
    }
    proc->info.start_sec = _kernel_info.uptime_sec;
    CONTEXT_INIT(proc->ctx);

    proc_update_vsyscall(proc);
    /* Fully built: publish. Pairs with the acquire load in proc_get(). */
    rcu_assign_pointer(_task_table[index], proc);
    return proc;
}

static inline void proc_free_heap(proc_t* proc) {
    proc_shrink_mem(proc, proc->space->heap_size/PAGE_SIZE);
    proc->space->heap_used = 0;
}

/*
 * One program header, copied out of the image before anything is acted on:
 * the image sits in a shm segment the caller (and whoever else has it
 * attached) can still write, so what was validated must be what is loaded.
 */
typedef struct {
    ewokos_addr_t vaddr;
    ewokos_addr_t span;    /* address space covered: max(memsz, filesz) */
    ewokos_addr_t filesz;  /* bytes taken from the image, clamped to it */
    uint32_t      offset;  /* of those bytes inside the image */
    uint32_t      flags;
} elf_seg_t;

#define ELF_PHNUM_MAX 64

static int32_t proc_load_segment(proc_t* proc,
        ewokos_addr_t vaddr,
        const uint8_t* src,
        ewokos_addr_t filesz,
        ewokos_addr_t span,
        bool exec) {
    ewokos_addr_t done = 0;

    while (done < span) {
        ewokos_addr_t cur_vaddr = vaddr + done;
        ewokos_addr_t chunk = PAGE_SIZE - (cur_vaddr & (PAGE_SIZE - 1));
        bool from_file = done < filesz;
        ewokos_addr_t left = (from_file ? filesz : span) - done;
        if (chunk > left)
            chunk = left;

        /*
         * The heap was grown over the whole span just before; a hole here
         * means the address space is not what the loader believes, and the
         * kernel alias of an unmapped page is not an address to write to.
         */
        if(resolve_phy_address(proc->space->vm, cur_vaddr) == 0)
            return -1;
        ewokos_addr_t kaddr = resolve_kernel_address(proc->space->vm, cur_vaddr);
        if(from_file) {
            /* Copy initialized bytes in page-sized chunks instead of byte-by-byte. */
            memcpy((void*)kaddr, src + done, chunk);
            /*
             * Code written through the kernel alias sits in this core's L1 D;
             * push it to the point of unification so instruction fetch (after
             * the I-cache drop at the end of proc_load_elf) reads the new image.
             */
            if(exec)
                dcache_clean_code_range((const void*)kaddr, chunk);
        }
        else {
            memset((void*)kaddr, 0, chunk);
        }
        done += chunk;
    }
    return 0;
}

/*
 * Read and check everything the loader will rely on, without touching the
 * process: ELF header, program header table and every header's address
 * range. Returns the kmalloc'ed segment table (caller frees) or NULL.
 */
static elf_seg_t* proc_elf_parse(const uint8_t* image, uint32_t size,
        uint32_t* seg_num, ewokos_addr_t* entry) {
    struct elf_header h32;
    struct elf64_header h64;
    bool is32;
    uint64_t phoff, ph_entry;
    uint32_t phnum, phsize, i;

    if(size < sizeof(struct elf_header))
        return NULL;
    memcpy(&h32, image, sizeof(h32));
    if(h32.ident.magic != ELF_MAGIC)
        return NULL;

    if(h32.ident.class == ELFCLASS_32) {
        is32 = true;
        if(h32.type != ELFTYPE_EXECUTABLE)
            return NULL;
        phoff = h32.phoff;
        phnum = h32.phnum;
        ph_entry = h32.entry;
        phsize = sizeof(struct elf_program_header);
    }
    else if(h32.ident.class == ELFCLASS_64) {
        is32 = false;
        if(size < sizeof(struct elf64_header))
            return NULL;
        memcpy(&h64, image, sizeof(h64));
        if(h64.type != ELFTYPE_EXECUTABLE)
            return NULL;
        phoff = h64.phoff;
        phnum = h64.phnum;
        ph_entry = h64.entry;
        phsize = sizeof(struct elf64_program_header);
    }
    else {
        return NULL;
    }

    /* the whole header table must lie inside the image */
    if(phnum == 0 || phnum > ELF_PHNUM_MAX)
        return NULL;
    if(phoff > size || (uint64_t)phnum * phsize > (uint64_t)size - phoff)
        return NULL;
    /* the entry point has to be an address the heap can hold */
    if(ph_entry >= (uint64_t)DL_WINDOW_BASE)
        return NULL;

    elf_seg_t* segs = (elf_seg_t*)kmalloc(phnum * sizeof(elf_seg_t));
    if(segs == NULL)
        return NULL;

    uint32_t nseg = 0;
    for(i = 0; i < phnum; i++) {
        const uint8_t* ph = image + (uint32_t)phoff + i * phsize;
        uint64_t vaddr, memsz, filesz, offset, span;
        uint32_t flags, type;

        if(is32) {
            struct elf_program_header p;
            memcpy(&p, ph, sizeof(p));
            type = p.type;
            vaddr = p.vaddr;
            memsz = p.memsz;
            filesz = p.filesz;
            offset = p.off;
            flags = p.flags;
        }
        else {
            struct elf64_program_header p;
            memcpy(&p, ph, sizeof(p));
            type = p.type;
            vaddr = p.vaddr;
            memsz = p.memsz;
            filesz = p.filesz;
            offset = p.off;
            flags = p.flags;
        }

        /* Only PT_LOAD describes memory to map.  Treating the metadata
         * headers as segments is not harmless: PT_GNU_STACK carries
         * vaddr 0 with PF_W, which would drag rw_heap_base down to 0 and
         * make the COW / lazy-backing range cover the read-only text. */
        if(type != ELF_PT_LOAD)
            continue;

        /* file bytes that are not in the image are not loaded */
        if(offset >= size) {
            offset = 0;
            filesz = 0;
        }
        else if(filesz > (uint64_t)size - offset) {
            filesz = (uint64_t)size - offset;
        }

        /*
         * The segment has to fit in the heap range [0, DL_WINDOW_BASE). It
         * covers whichever of memsz/filesz is larger, so the copy below can
         * never run past the pages the heap was grown by.
         */
        span = (memsz > filesz) ? memsz : filesz;
        if(vaddr > (uint64_t)DL_WINDOW_BASE ||
                span > (uint64_t)DL_WINDOW_BASE - vaddr) {
            kfree(segs);
            return NULL;
        }

        segs[nseg].vaddr = (ewokos_addr_t)vaddr;
        segs[nseg].span = (ewokos_addr_t)span;
        segs[nseg].filesz = (ewokos_addr_t)filesz;
        segs[nseg].offset = (uint32_t)offset;
        segs[nseg].flags = flags;
        nseg++;
    }

    if(nseg == 0) {
        kfree(segs);
        return NULL;
    }
    *seg_num = nseg;
    *entry = (ewokos_addr_t)ph_entry;
    return segs;
}

static inline bool proc_shm_attached(proc_t* proc, int32_t shm_id) {
    for(uint32_t i = 0; i < SHM_MAX; i++) {
        if(proc->space->shms[i] == shm_id)
            return true;
    }
    return false;
}

/*
 * An exec throws the old image away, and with it everything that points
 * into it: irq registrations (they carry the old uuid and a handler address
 * that means nothing in the new image), a handler scene saved for the old
 * image (restoring it later would resume the new image at an old-image pc),
 * and requests accepted as an ipc server (the code that would answer them
 * is gone, so they are failed now instead of left to their callers'
 * timeouts). The handler stacks stay: they are plain anonymous pages.
 */
static void proc_exec_reset_handlers(proc_t* proc) {
    proc_space_t* space = proc->space;

    interrupt_release(proc);
    proc_interrupt_t* intr = &space->interrupt;
    if(intr->state != INTR_STATE_IDLE) {
        intr->state = INTR_STATE_IDLE;
        proc_untrack_interrupt_timeout(proc);
        memset(&intr->saved_state, 0, sizeof(saved_state_t));
        proc_ipc_res_snapshot_clear(&intr->saved_ipc_res);
    }
    intr->counter = 0;
    intr->pending = 0;
    intr->restore_pending = 0;
    intr->entry = 0;
    intr->data = 0;
    intr->interrupt = 0;
    proc_interrupt_wakeup_all(proc);

    /* a signal still queued keeps its snapshot: proc_switch() takes the
       frame when it delivers, and that will be the new image's */
    signal_t* sig = &space->signal;
    if(sig->working) {
        sig->working = false;
        if(!sig->do_switch) {
            memset(&sig->saved_state, 0, sizeof(saved_state_t));
            proc_ipc_res_snapshot_clear(&sig->saved_ipc_res);
        }
    }

    ipc_server_t* server = &space->ipc_server;
    if(server->entry != 0) {
        proc_ipc_clear(proc);
        proc_ipc_wakeup_all(proc);
        memset(&server->saved_state, 0, sizeof(saved_state_t));
        proc_ipc_res_snapshot_clear(&server->saved_ipc_res);
        server->entry = 0;
        server->extra_data = 0;
    }
}

/* proc_load loads the given ELF process image into the given process.
 * cmd: new command line, NULL keeps the current one.
 * shm_id: shared memory id containing the ELF image (already populated by caller).
 * size: size of the ELF image.
 *
 * Returns 0 on success. -1 means the image was refused and the process is
 * exactly as it was (still attached to the shm if it was before), so the
 * caller simply fails the exec. PROC_LOAD_ELF_FATAL means the old image has
 * already been torn down: the process has nothing left to run and must be
 * ended by the caller. */
int32_t proc_load_elf(proc_t *proc, const char* cmd, int32_t shm_id, uint32_t size) {
    uint32_t prog_header_count = 0;
    uint32_t i = 0;
    ewokos_addr_t entry = 0;

    if(proc == NULL || proc->space == NULL || shm_id <= 0)
        return -1;

    /* Map the shm containing the ELF image directly - no memcpy needed */
    bool was_attached = proc_shm_attached(proc, shm_id);
    uint8_t* proc_image = (uint8_t*)shm_proc_map(proc, shm_id);
    if(proc_image == NULL)
        return -1;

    /*
     * size is the caller's claim. Every offset below is checked against it,
     * so it must not reach past the segment itself: the next thing in the
     * shm window is somebody else's segment, or nothing at all.
     */
    elf_seg_t* segs = NULL;
    if((ewokos_addr_t)size <= shm_size(shm_id))
        segs = proc_elf_parse(proc_image, size, &prog_header_count, &entry);
    if(segs == NULL) {
        if(!was_attached)
            shm_proc_unmap(proc, (void*)proc_image);
        return -1;
    }

    /* ---- point of no return: the old image goes now ---- */

    /* before the uuid changes: the irq table is keyed by the old one */
    mailbox_cleanup(proc, true);
    proc_exec_reset_handlers(proc);
    proc->info.uuid = ++_proc_uuid; //load elf means a totally new proc
    if(cmd != NULL)
        sstrncpy(proc->info.cmd, cmd, PROC_INFO_MAX_CMD_LEN - 1);

    proc_free_heap(proc);
    proc->space->rw_heap_base = 0;
    /* an exec replaces the whole image, so anything dlopen()'d into the
       anonymous window by the previous image goes with it */
#if DL_WINDOW_SLOTS > 0
    ipc_buffer_release_all(proc->space);
    dl_window_release(proc->space);
#endif
    /*
     * A child forked from a thread ran on the inherited stack copy until
     * now; the new image starts on the main stack, so release the copy.
     * Syscalls run on the kernel SVC stack, never on this user stack.
     * Handler stacks stay: they are reused by the new image.
     */
    if(proc->space->fork_stack_base != 0) {
        thread_stack_free(proc, proc->space->fork_stack_base);
        proc->space->fork_stack_base = 0;
    }

    int32_t res = 0;
    for (i = 0; i < prog_header_count && res == 0; i++) {
        /* make enough room for this section */
        ewokos_addr_t vaddr = segs[i].vaddr;
        ewokos_addr_t span = segs[i].span;
        uint32_t flags = segs[i].flags;

        uint8_t rdonly = 0;
        bool exec = (flags & 0x1) != 0; /* PF_X */
        if((flags & 0x2) == 0) {
            rdonly = 1;
        }
        else {
            if(proc->space->rw_heap_base == 0)
                proc->space->rw_heap_base = vaddr;
            else if(vaddr < proc->space->rw_heap_base)
                proc->space->rw_heap_base = vaddr;
        }

        ewokos_addr_t old_heap_size = proc->space->heap_size;
        ewokos_addr_t need_heap_size = ALIGN_UP(vaddr + span, PAGE_SIZE);
        if (proc->space->heap_size < need_heap_size) {
            ewokos_addr_t expand_pages = (need_heap_size - proc->space->heap_size) / PAGE_SIZE;
            if(expand_pages > 0x7fffffffu ||
                    proc_expand_mem(proc, (int32_t)expand_pages) != 0) {
                res = PROC_LOAD_ELF_FATAL;
                break;
            }
            proc->space->heap_used += expand_pages * PAGE_SIZE;
        }

        if(proc_load_segment(proc, vaddr, proc_image + segs[i].offset,
                segs[i].filesz, span, exec) != 0) {
            res = PROC_LOAD_ELF_FATAL;
            break;
        }

        if(rdonly) {
            while (old_heap_size < proc->space->heap_size) {
                ewokos_addr_t phy_page = (ewokos_addr_t)resolve_phy_address(proc->space->vm, old_heap_size);
                if(phy_page == 0 ||
                        map_page(proc->space->vm,
                            old_heap_size,
                            phy_page,
                            AP_RW_R, PTE_ATTR_WRBACK) != 0) {
                    res = PROC_LOAD_ELF_FATAL;
                    break;
                }
                old_heap_size += PAGE_SIZE;
            }
            /*
             * RW->RO downgrade of live PTEs: publish it now. The address-
             * space switch no longer invalidates the TLB (ASID tagging), so
             * a writable entry must not be left to outlive this remap.
             */
            flush_tlb();
        }
    }
    kfree(segs);

    if(res != 0) {
        /* half an image: the caller ends the process, which also drops
           whatever heap got built and every shm it still has attached */
        if(!was_attached)
            shm_proc_unmap(proc, (void*)proc_image);
        return res;
    }

    if(proc->space->rw_heap_base < 0x400)
            proc->space->rw_heap_base = 0x400; //1024
    /*
     * Every executable segment has been cleaned to PoU above; now drop the
     * I-cache on all cores so no line of the previous image (same VAs after
     * an exec, or another core that ran it) can be fetched.
     */
    invalidate_icache_all();
    proc->space->malloc_base = proc->space->heap_size;
    ewokos_addr_t user_stack_base =  proc_get_user_stack_base(proc);
    uint32_t pages = proc_get_user_stack_pages(proc);
    proc->ctx.sp = ALIGN_DOWN(user_stack_base + pages*PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
    proc->ctx.pc = entry;
    proc->ctx.lr = entry;
    /*
     * A new image gets new thread_locals: the block the previous image hung
     * off TPIDR_EL0 belongs to the old heap, and the new program must start
     * from its own initial values rather than inherit stale ones.
     */
    proc->tls_base = 0;
    /*
     * A new image re-bases the proc's authority on its current uid:
     * privileged images (uid <= 0) get the root capset, user images start
     * with an empty cnode regardless of what the fork parent held.
     */
    proc_cap_on_exec(proc);
    proc_ready(proc);
    shm_proc_unmap(proc, (void*)proc_image);

    proc_update_vsyscall(proc);
    return 0;
}

void proc_usleep(context_t* ctx, uint32_t count) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL)
        return;

    /*
     * No READY fast path here: sleeping must honour its full duration.
     * Skipping the sleep when state == READY turned every paced daemon
     * (e.g. xserverd's frame-pacing usleep) into a hot loop under IPC
     * load - each restored/preempted context is transiently re-queued
     * READY by proc_ready(), which cancelled the pacing sleep over and
     * over. A READY mark means "reschedulable bookkeeping", not
     * "urgent work pending": single-task IPC requests are served by
     * immediate context hijack, so nothing is left waiting for the
     * sleeper. The timer (renew_sleep_counter) always wakes it, so
     * sleeping here cannot strand the process.
     */
    proc_lock_enter();
    cproc->sleep_counter = count;
    proc_unready_locked(cproc, SLEEPING);
    proc_lock_leave();
    proc_account_pause_current();
    schedule(ctx);
    proc_account_resume_current();
}
    
void proc_block_by(context_t* ctx, proc_t* proc, ewokos_addr_t token) {
    if(proc == NULL)
        return;
    proc_lock_enter();
    /*
     * A wakeup may arrive between userspace finishing its readiness re-check
     * and the actual SYS_BLOCK trap. In that gap the proc is still RUNNING
     * (the common self-block case) or was only pushed READY by the waker, so
     * proc_wakeup_by() merely LATCHED the wake (wake_pending) instead of
     * clearing a BLOCK. Consume a compatible pending wake here regardless of
     * READY vs RUNNING and do NOT block; otherwise that edge is lost until
     * some unrelated later event (e.g. the peer closing) - the bug that made a
     * pipe reader (node token) OR an IPC caller (generic token 0) sleep with
     * its result already produced and only recover after close.
     *
     * wake_pending is checked instead of "wake_by != 0" because a generic
     * IPC/signal wake carries token 0, which is a VALID wake yet identical to
     * the "no wake" sentinel - that ambiguity was the residual lost wakeup.
     *
     * A generic block (token 0) accepts any pending wake; a node-scoped block
     * accepts a generic (wake_by 0) or same-node wake, so an unrelated node's
     * edge cannot spuriously satisfy us.
     */
    bool run_now = false;
    if(proc->wake_pending) {
        /*
         * A generic block (token 0: IPC-return wait, waitpid, signal) accepts
         * any pending wake. A node-scoped block (token != 0: vfs_block) must be
         * released ONLY by a wake carrying the SAME node token. A leftover
         * GENERIC (wake_by == 0) wake - e.g. the token-0 IPC-return wake that
         * every ipc_call() inside vfs_block() produces - must NOT satisfy a
         * node block, otherwise proc_block_by(node) returns without blocking
         * and vfs_block()'s check-register-block loop busy-spins
         * (re-register/re-block) forever, starving the guest until an unrelated
         * event finally changes the poll state. Node wakes always carry a
         * non-zero node token (see wakeup_proc -> proc_wakeup_by(pid, node_id)),
         * so requiring wake_by == token here loses nothing real.
         */
        bool compatible = (token == 0) ? true : (proc->wake_by == token);
        /*
         * A latched NON-ZERO token that mismatches a node block is a real
         * node edge from another node this proc is (stale-)registered on.
         * It must NOT be silently dropped into a block: the keep-earliest
         * branch in proc_wakeup_by() may have already discarded OUR node's
         * edge in favor of this one, so blocking here strands the proc
         * forever even though its event already fired. Return instead and
         * let the level-triggered userspace loop (vfs_block()) re-check the
         * node's sticky poll state and re-block - one spurious iteration at
         * worst. Token-0 latches (IPC-return artifacts of the ipc_calls
         * inside vfs_block() itself) keep the old drop-and-block behavior:
         * treating them as wakes makes the check-register-block loop spin.
         */
        bool foreign_node_wake = (!compatible && proc->wake_by != 0);
        proc->wake_pending = 0;
        proc->wake_by = 0;
        if(compatible || foreign_node_wake)
            run_now = true;
        /* else: latched generic (token 0) IPC artifact vs node block -
         * drop it and block for our own token. */
    }
    else if(proc->info.state == READY) {
        /* made runnable generically (IPC dispatch/signal/etc) with no scoped
         * wake to honor: run instead of blocking. */
        run_now = true;
    }

    if(run_now) {
        if(proc->info.state == READY)
            proc->info.state = RUNNING;
        proc->block_by = 0;
        proc_lock_leave();
        return;
    }
    /*
     * Hold the lock through proc_unready_locked() to close the race window
     * where another core's proc_ready() (e.g. from IPC dispatch) could
     * enqueue us between the check above and the state transition
     * to BLOCK. Without this, a cross-core IPC wakeup can be lost.
     */
    proc->block_by = token;
    /*
     * An untimed block must not carry a sleep_counter: the timer release in
     * renew_sleep_counter() treats BLOCK + counter > 0 as a timed poll-block
     * deadline. A stale counter can linger after a SLEEPING proc was woken
     * generically (the counter is only zeroed by the timer expiry path).
     */
    proc->sleep_counter = 0;
    proc_unready_locked(proc, BLOCK);
#if defined(__aarch64__) && defined(KERNEL_SMP)
    /* A queued CALL has already woken its receiver, or finish() has
     * published the ticket and woken its waiter. With no competing task
     * we can consume that ready link in proc_switch itself, without a
     * second scheduler lock round trip. WAIT still collects the ticket. */
    if(!token && (proc->mb_frame == EWOK_MB_WAIT || proc->mb_frame == EWOK_MB_REG_RECV)) {
        unsigned core = get_core_id();
        queue_t* q = &_ready_queue[core];
        if(q->num == 1 && !_mail_inbox[core].head && proc == get_current_proc()) {
            proc_t* peer = q->head->data;
            unsigned frame = proc->mb_frame == EWOK_MB_WAIT ? EWOK_MB_REG_RECV : EWOK_MB_WAIT;
            if(peer->mb_frame == frame && peer->info.state == READY &&
                    peer->info.core == core && below_run_cap(peer, core)) {
                mailbox_age_check(&mailbox_age[core], 1);
                proc_account_pause_current();
                proc_switch(ctx, peer, false);
                proc_lock_leave();
                return;
            }
        }
    }
#endif
    proc_lock_leave();
    if(proc == get_current_proc())
        proc_account_pause_current();
    //proc_block_saved_state(pid_by, event, cproc);
    schedule(ctx);
    if(proc == get_current_proc())
        proc_account_resume_current();
}

void proc_block(context_t* ctx, proc_t* proc) {
    proc_block_by(ctx, proc, 0);
}

/*
 * Timed block used to emulate poll()/select() with a finite timeout.
 *
 * Differences from proc_block_by():
 *  - timeout_usec > 0 releases the block at the deadline even when no wake
 *    arrives (renew_sleep_counter() counts a BLOCK state that carries a
 *    sleep_counter down to zero). timeout_usec == 0 blocks forever.
 *  - A latched GENERIC (wake_by == 0) pending wake is DROPPED instead of
 *    satisfying the block. Every ipc_call() the caller issued while
 *    registering its waiters (vfs_block_raw / piped PIPE_POLL_WAIT) leaves
 *    such a token-0 wake latched; honoring it here would make the block
 *    return immediately and turn poll() back into a hot probe loop. Real
 *    device edges always wake with a non-zero node token, so they still
 *    satisfy the block (generic block: any node token; node block: the
 *    matching token). The timeout bounds any edge lost to this discard.
 */
void proc_block_by_timeout(context_t* ctx, proc_t* proc, ewokos_addr_t token,
        uint32_t timeout_usec) {
    if(proc == NULL)
        return;
    proc_lock_enter();
    bool run_now = false;
    if(proc->wake_pending) {
        bool compatible = (token == 0) ? (proc->wake_by != 0)
                                       : (proc->wake_by == token);
        /*
         * A mismatched NON-ZERO token is a real edge from another node this
         * proc is (stale-)registered on: return without blocking so the
         * level-triggered userspace loop re-checks, same rule as
         * proc_block_by(). A generic token-0 latch is only an IPC artifact
         * here: drop it and really block.
         */
        bool foreign_node_wake = (!compatible && proc->wake_by != 0);
        proc->wake_pending = 0;
        proc->wake_by = 0;
        if(compatible || foreign_node_wake)
            run_now = true;
    }
    else if(proc->info.state == READY) {
        run_now = true;
    }

    if(run_now) {
        if(proc->info.state == READY)
            proc->info.state = RUNNING;
        proc->block_by = 0;
        proc_lock_leave();
        return;
    }
    proc->block_by = token;
    /*
     * sleep_counter doubles as the deadline while state == BLOCK; the timer
     * tick releases the block on expiry. proc_wakeup_by() zeroes it when a
     * real wake releases the block early, so a late expiry can never fire a
     * spurious wake on an unrelated later sleep.
     */
    proc->sleep_counter = timeout_usec;
    proc_unready_locked(proc, BLOCK);
    proc_lock_leave();
    if(proc == get_current_proc())
        proc_account_pause_current();
    schedule(ctx);
    if(proc == get_current_proc())
        proc_account_resume_current();
}

/*
 * Who may wait for (and so reap) a task: a thread is joined from inside its
 * own address space, a process is collected by the process that forked it.
 * Anybody else used to be able to take a stranger's exit status away from
 * its parent, and a task waiting for itself slept until it was killed.
 */
static bool proc_wait_allowed(proc_t* cproc, proc_t* p) {
    if(p == cproc)
        return false;
    if(p->info.type == TASK_TYPE_THREAD)
        return p->space != NULL && p->space == cproc->space;

    proc_t* owner = proc_get_proc(cproc);
    return owner != NULL && p->wait_owner_pid == owner->info.pid;
}

void proc_waitpid(context_t* ctx, int32_t pid) {
    proc_t* cproc = get_current_proc();
    proc_t* p;
    ctx->gpr[0] = -1;
    if(cproc == NULL || pid < 0 || pid >= _kernel_config.max_task_num)
        return;

    proc_lock_enter();
    p = _task_table[pid];
    if(p == NULL || p->info.state == UNUSED || !proc_wait_allowed(cproc, p)) {
        proc_lock_leave();
        return;
    }
    if(p->info.state == ZOMBIE) {
        int32_t code = p->exit_code;
        /*
         * The exit code is collected here, so the grace a zombie is kept for
         * its parent is over: one that cannot be buried right now (threads
         * of it still to be reaped, or still on a cpu) goes with the next
         * sweep instead of holding its slot for the whole grace.
         */
        p->zombie_since_usec = 0;
        proc_lock_leave();
        p = proc_take_zombie_by_pid(pid);
        if(p != NULL)
            proc_funeral(p);
        ctx->gpr[0] = code;
        return;
    }

    /*
     * Child still alive: park in WAIT and hand the cpu away. A blocked task
     * only ever resumes in userspace (schedule() swaps ctx for the next
     * task's trap frame and the kernel never returns into this function on
     * the waiter's behalf), so the re-check after a wake cannot live here.
     * Return SYS_WAIT_PID_AGAIN instead: libc's ewok_waitpid() re-issues the
     * syscall, which re-checks the child at entry and either reaps the
     * zombie (exit code) or parks again. Wake edges that are not the
     * child's exit (lingering vfsd wait-queue entries, pipe stamps, generic
     * IPC returns) therefore cost one extra syscall instead of cutting the
     * wait short - that early return made the shell print its next prompt
     * before the child's output reached the console.
     *
     * Publish WAIT while holding the proc lock so a fast child exit cannot
     * run proc_wakeup_waiting(pid) before the parent becomes visible as a
     * waiter, otherwise the wake edge is lost and waitpid() sleeps forever.
     */
    cproc->info.wait_for = pid;
    proc_unready_locked(cproc, WAIT);
    proc_lock_leave();
    /* schedule() replaces ctx with the next task's trap frame: the return
     * value must be stored before it and nothing may write ctx after it. */
    ctx->gpr[0] = SYS_WAIT_PID_AGAIN;
    proc_account_pause_current();
    schedule(ctx);
    proc_account_resume_current();
}

static void proc_wakeup_state(proc_t* proc, bool inbox) {
    if(proc->space == NULL)
        return;

    /*
     * Interrupt work that has already been posted to a process
     * (INTR_STATE_START) must preempt ordinary READY tasks on that target
     * core, otherwise the handler can sit behind unrelated runnable work
     * until the watchdog fires even though the IRQ has already been
     * delivered cross-core.
     */
    bool push_head = (proc->space->interrupt.state == INTR_STATE_START);
    if(inbox) {
        proc->info.state = READY;
        proc->mb_urgent = push_head || proc->mb_boosted || funded_slice(proc);
        proc_track_priority_update(proc);
        queue_link(&_mail_inbox[proc->info.core], &proc->ready_item, proc);
    } else proc_ready_with_order(proc, push_head);
    /*
     * An ipc dispatch wake (do_switch armed by proc_ipc_do_task right
     * before the server is woken) borrows the main context only for the
     * handler: the saved main-loop state - a SLEEPING state included,
     * with its remaining sleep_counter - must survive so SYS_IPC_END can
     * restore it and the server resumes its interrupted usleep instead of
     * having every request cut the sleep short. A wake with no dispatch
     * pending is a real event and still cancels the saved sleep.
     */
    if(!proc->space->ipc_server.do_switch)
        proc->space->ipc_server.saved_state.state = READY;
    proc->space->signal.saved_state.state = READY;
    proc->space->interrupt.saved_state.state = READY;
}

static void proc_wakeup_all_state(proc_t* p) {
    proc_wakeup_state(p, false);
}

unsigned proc_mailbox_pending(unsigned core) {
    return _mail_inbox[core].num;
}

unsigned proc_mailbox_load(unsigned core) {
    return _ready_queue[core].num + proc_mailbox_pending(core);
}

/* Producer holds proc_lock. Only the empty-to-nonempty edge needs a kick.
 * Consumer takes the same lock to drain, so a racing new edge cannot get
 * lost between clearing the queue and checking for work. */
void proc_mailbox_remote(proc_t* p, unsigned direction) {
    unsigned core = p->info.core;
    ipc_core_stats_t* s = mailbox_core(core);
    bool kick = !_mail_inbox[core].head;
    proc_ipc_cancel_wait(p);
    p->wake_pending = 0;
    p->wake_by = p->sleep_counter = 0;
    p->mb_posted = mailbox_clock();
    p->mb_drained = 0;
    p->mb_direction = direction;
    proc_wakeup_state(p, true);
    s->posted++;
    if(_mail_inbox[core].num > s->peak) s->peak = _mail_inbox[core].num;
#ifdef KERNEL_SMP
#ifdef __aarch64__
    if(kick && mailbox_post_idle(core)) kick = false;
#endif
    if(kick) {
        s->kicks++;
        _cpu_cores[core].need_resched = 1;
        __sync_synchronize();
        ipi_send(core);
    } else s->coalesced++;
#else
    (void)kick;
#endif
}

/* Also batch regular endpoint wakes, preserving scoped and early edges. */
void proc_mailbox_notify(proc_t* p, unsigned direction) {
#ifdef KERNEL_SMP
    proc_lock_enter();
    if(p && p->info.core != get_core_id() && p->info.state == BLOCK &&
            !p->block_by && p->space) {
        proc_mailbox_remote(p, direction);
        proc_lock_leave();
        return;
    }
    proc_lock_leave();
#endif
    proc_wakeup(p);
}

/* IRQ entry drains before kernel_lock. Only touch scheduler-owned fields
 * under proc_lock here. A local schedule can also consume the batch. */
static void drain_mailbox_locked(unsigned core) {
    queue_t* inbox = &_mail_inbox[core];
    proc_t* p;
    while((p = queue_pop(inbox)) != NULL) {
        p->mb_drained = mailbox_clock();
        mailbox_trace(core, p->mb_direction, p->mb_posted, p->mb_drained);
        mailbox_core(core)->drained++;
        if(p->mb_urgent)
            queue_link_head(&_ready_queue[core], &p->ready_item, p);
        else {
            queue_link(&_ready_queue[core], &p->ready_item, p);
#if defined(__aarch64__) && defined(KERNEL_SMP)
            mailbox_age[core].horizon = _ready_queue[core].num;
#endif
        }
    }
}

/* Pause accounting and drain the inbox under a single acquisition. Do
 * not carry proc_lock into kernel_lock, including on an idle CPU. */
bool proc_irq_pause_and_drain(void) {
    proc_lock_enter();
    proc_t* p = get_current_proc();
    if(p) proc_account_switch_out(p, proc_account_now_usec());
#ifdef KERNEL_SMP
    unsigned core = get_core_id();
    if(_mail_inbox[core].head) drain_mailbox_locked(core);
    bool idle = p && p->is_core_idle_proc && p->info.state == RUNNING &&
        !_ready_queue[core].head && !_cpu_cores[core].need_resched;
#else
    bool idle = false;
#endif
    proc_lock_leave();
    return idle;
}

void proc_wakeup_by(proc_t* proc, ewokos_addr_t token) {
    proc_lock_enter();
    if(proc == NULL || proc->info.state == UNUSED ||
            proc->info.state == ZOMBIE) {
        proc_lock_leave();
        return;
    }
    proc_ipc_cancel_wait(proc);

    /*
     * Node-scoped wakeup. token 0 is a generic/unconditional wake (IPC,
     * signals, waitpid, interrupts) and always applies. A non-zero token is a
     * VFS node id: if the proc is blocked on a DIFFERENT specific node, this
     * edge is not for it and must be ignored. Without this the kernel wakeup
     * is unconditional and an event on one node (e.g. tty keyboard RD) wrongly
     * releases a proc blocked on an unrelated node (e.g. a shell pipe write).
     */
    if(proc->info.state == BLOCK) {
        if(token != 0 && token != PROC_WAKE_FORCE &&
                proc->block_by != 0 && proc->block_by != token) {
            proc_lock_leave();
            return;
        }
        if(token == 0 && proc->block_by != 0) {
            /*
             * Scoped park (fork-clone token or VFS node): a generic edge
             * (IPC reply, signal, kev) must not release it early - the
             * fork parent would run waitpid() before the core daemon
             * cloned the child, and the child would exec before vfsd
             * dup'd its fd table. Latch instead; the park owner's token
             * wake (or a force wake) releases it, and level-triggered
             * re-checks make the extra edge safe.
             */
            if(!proc->wake_pending) {
                proc->wake_pending = 1;
                proc->wake_by = 0;
            }
            proc_lock_leave();
            return;
        }
        proc->block_by = 0;
        /*
         * Cancel a pending timed poll-block deadline: the wake already
         * releases the proc, and a leftover sleep_counter would fire a
         * spurious ready-edge when it expires.
         */
        proc->sleep_counter = 0;
        proc->wake_by = 0;
        proc->wake_pending = 0;
        proc_wakeup_all_state(proc);
    }
    else {
        /*
         * Not blocked yet. Latch the wake so an edge landing in the gap
         * between VFS registration and proc_block() is not lost, and tag it
         * with the token so only a matching (or generic) block consumes it.
         * wake_pending marks presence explicitly because token 0 (a valid
         * generic wake) is otherwise indistinguishable from "no wake".
         *
         * Preserve a previously latched non-zero node token against a later
         * generic wake (token 0). vfs_block() issues multiple ipc_call()
         * round-trips before the final proc_block_by(node); their generic
         * return wakes must not overwrite the real node-scoped wake that just
         * arrived from vfsd/netd, otherwise proc_block_by(node) drops the
         * downgraded generic wake as incompatible and sleeps forever.
         */
        proc_wakeup_all_state(proc);
        if(!proc->wake_pending) {
            proc->wake_by = token;
            proc->wake_pending = 1;
        }
        else if(proc->wake_by == 0 && token != 0) {
            /* Upgrade a generic pending wake to a specific node wake. */
            proc->wake_by = token;
        }
        else if(proc->wake_by != 0 && token == 0) {
            /* Keep the stronger node-scoped wake. */
        }
        else if(proc->wake_by != 0 && token != 0 && proc->wake_by != token) {
            /*
             * Preserve the earliest node-scoped wake. A self-blocking thread
             * (e.g. accept()/poll()) can receive multiple IPC round-trip wakes
             * from unrelated nodes before it finally traps into proc_block_by()
             * for the node it just registered with vfsd. If a later different
             * node overwrites the original token here, proc_block_by(target)
             * drops the mismatched wake as incompatible and sleeps forever even
             * though the real target node already fired. VFS still keeps level
             * state per node, so losing the later edge is less harmful than
             * clobbering the first one that is about to be consumed.
             */
        }
        else {
            proc->wake_by = token;
        }
    }
    proc_lock_leave();
#ifdef KERNEL_SMP
    if(_cpu_cores[proc->info.core].actived) {
        _cpu_cores[proc->info.core].need_resched = 1;
        if(proc->info.core != get_core_id()) {
        ipi_send(proc->info.core);
        }
    }
#endif
}

void proc_wakeup(proc_t* proc) {
    proc_wakeup_by(proc, 0);
}

static inline char* proc_clone_addr_to_ptr(proc_t* proc, ewokos_addr_t addr) {
    ewokos_addr_t phy = resolve_phy_address(proc->space->vm, addr);
    if(phy == 0) {
        return NULL;
    }
    return (char*)P2V(phy);
}

static inline void proc_page_clone(proc_t* to, ewokos_addr_t to_addr, proc_t* from, ewokos_addr_t from_addr) {
    char *to_ptr = proc_clone_addr_to_ptr(to, to_addr);
    char *from_ptr = proc_clone_addr_to_ptr(from, from_addr);
    if(to_ptr == NULL || from_ptr == NULL) {
        printf("panic: proc_page_clone invalid addr to=0x%llx from=0x%llx\n",
                (unsigned long long)to_addr,
                (unsigned long long)from_addr);
        return;
    }
    memcpy(to_ptr, from_ptr, PAGE_SIZE);
}

/*
 * fork() called from an IPC worker thread (a driver's loop_step_threaded
 * poll spawning a helper, e.g. usbhostd mounting a hotplugged MSC stick):
 * the child is a new PROC, so proc_init_user_stack() mapped only the main
 * stack at USER_STACK_TOP - STACK_PAGES*PAGE_SIZE. The context the child
 * inherits still points into the CALLING THREAD's stack region, which is
 * mapped in the parent's shared space but nowhere in the child. Clone
 * that kmalloc_vm block at the same VA in the child so the page copy
 * below lands and the child can resume long enough to exec.
 */
static int32_t proc_clone_thread_stack(proc_t* child, proc_t* parent) {
    ewokos_addr_t base = parent->thread_stack_base;

    if(base == 0)
        return -1;
    if(child->space->fork_stack_base == base)
        return 0;
    if(child->space->fork_stack_base != 0)
        return -1; /* a different region already owns the inherited slot */
    if(kmalloc_vm_clone(child->space->vm, parent->space->vm, (void*)base) == NULL)
        return -1;
    for(uint32_t i = 0; i < THREAD_STACK_PAGES; i++)
        arch_mark_stack_pte_noexec(child->space->vm, base + PAGE_SIZE*i);
    flush_tlb_nosweep();
    child->space->fork_stack_base = base;
    return 0;
}

static int32_t proc_clone(proc_t* child, proc_t* parent) {
    uint32_t pages = parent->space->heap_size / PAGE_SIZE;
    if((parent->space->heap_size % PAGE_SIZE) != 0)
        pages++;

    // Copy On Write
    uint32_t p;
    for(p=0; p<pages; ++p) { 
        ewokos_addr_t v_addr = (ewokos_addr_t)p * PAGE_SIZE;
        ewokos_addr_t phy_page_addr = resolve_phy_address(parent->space->vm, v_addr);

        /*
         * Some virtual pages below heap_size are reserved but not backed yet.
         * Skip those holes instead of remapping them to physical 0.
         */
        if(phy_page_addr == 0)
            continue;

        if(map_page_ref(child->space->vm,
                v_addr,
                phy_page_addr,
                AP_RW_R, PTE_ATTR_WRBACK) != 0) { // share page table to child with read only permissions, and ref the page
            /*
             * Page-table memory ran out. A child missing this page would
             * later fault a zero page in where its parent has data, so the
             * fork fails instead; heap_size covers what did get shared and
             * the funeral of the child drops those references again.
             */
            child->space->heap_size = v_addr;
            flush_tlb_nosweep();
            return -1;
        }

        map_page(parent->space->vm,
                v_addr,
                phy_page_addr,
                AP_RW_R, PTE_ATTR_WRBACK); // set parent page table with read only permissions
    }
    /* COW descriptors published per-line by map_page/map_page_ref: TLB-only. */
    flush_tlb_nosweep();
    child->space->heap_size = (ewokos_addr_t)pages * PAGE_SIZE;
    /*
     * Preserve the parent's actual heap break. User-space allocators keep
     * their current break in process memory and continue from there after
     * fork(), so resetting heap_used to heap_size desynchronizes kernel/user
     * heap state in the child.
     */
    child->space->heap_used = parent->space->heap_used;

    // Copy the process user stack via its user virtual addresses. The
    // user_stack[] array stores kernel backing-page pointers, not process
    // virtual addresses, so passing it into resolve_kernel_address() will
    // translate an unmapped address and can collapse to P2V(0).
    int32_t i;
    ewokos_addr_t user_stack_base = proc_get_user_stack_base(parent);
    uint32_t stack_pages = proc_get_user_stack_pages(parent);
    if(parent->info.type == TASK_TYPE_THREAD &&
            proc_clone_thread_stack(child, parent) != 0) {
        printf("panic: kfork cannot map thread stack base=0x%llx for child(%d)\n",
                (unsigned long long)user_stack_base, child->info.pid);
        return -1;
    }
    for(i=0; i<(int32_t)stack_pages; i++) {
        ewokos_addr_t vaddr = user_stack_base + PAGE_SIZE*i;
        proc_page_clone(child, vaddr, parent, vaddr);
    }
    child->space->malloc_base = parent->space->malloc_base;
    child->space->rw_heap_base = parent->space->rw_heap_base;
    /*
     * A child that has not exec'd yet inherits the parent's loaded objects, so
     * the anonymous-mapping window has to come across too: the plugin pointers
     * sitting in the heap and stack just copied still refer to those addresses.
     * Propagate a failure rather than continue - a child with a half-built
     * window would fault on an address its parent had valid, which is far
     * harder to diagnose than a fork that reports it could not complete.
     */
#if DL_WINDOW_SLOTS > 0
    if(dl_window_clone(child->space, parent->space) != 0)
        return -1;
#endif
    return 0;
}

proc_t* kfork_raw(context_t* ctx, int32_t type, proc_t* parent) {
    proc_t *child = NULL;
    child = proc_create(type, parent);
    if(child == NULL) {
        /*
         * Task table full. Terminated tasks normally sit as zombies until
         * the 1Hz funeral sweep frees their slots; a burst (e.g. multi_task
         * ipc worker threads at boot) can exhaust the table before then.
         * Bury the waiting zombies now and retry once before giving up.
         */
        proc_zombie_funeral(true);
        child = proc_create(type, parent);
    }
    if(child == NULL) {
        printf("panic: kfork create proc failed!!(%d)\n", parent->info.pid);
        return NULL;
    }
    if(ctx != NULL)
        memcpy(&child->ctx, ctx, sizeof(context_t));
    else
        memcpy(&child->ctx, &parent->ctx, sizeof(context_t));
    child->ctx.gpr[0] = 0;
#ifdef ARCH_FPU_STATE_SIZE
    /*
     * The memcpy above also copied context_t.fpu. When ctx is a trap frame its
     * fpu region is uninitialized kernel-stack garbage (interrupt.S never
     * fxsave's into the on-stack frame), which a later fxrstor would fault on.
     * Re-capture the live FPU state instead: the kernel is -mno-sse so xmm
     * still holds the forking parent's user state, giving the child a valid
     * image and correct fork inheritance.
     */
    arch_fpu_save(child->ctx.fpu);
#endif

    if(type == TASK_TYPE_PROC) {
        if(proc_clone(child, parent) != 0 || px_clone(child->space, parent->space) != 0) {
            printf("panic: kfork clone failed!!(%d)\n", parent->info.pid);
            /*
             * The half-built child never ran and nobody was told its pid:
             * bury it. Detached, so the funeral sweep takes it at once
             * instead of keeping a zombie for a parent that cannot wait on
             * a fork that failed.
             */
            proc_terminate(ctx, child);
            child->info.father_pid = 0;
            return NULL;
        }
        /*printf("clone: \n\tfather: 0x%x->0x%x\n\tchild:  0x%x->0x%x\n",
                parent->space->malloc_base, parent->space->heap_size,
                child->space->malloc_base, child->space->heap_size);
                */
    }
    else {
        child->ctx.sp = ALIGN_DOWN(child->thread_stack_base + THREAD_STACK_PAGES*PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
        /* A thread starts with fresh thread_locals: drop the creator's TLS base
         * the context copy carried in, so it cannot free the parent's block. */
        child->tls_base = 0;
        arch_proc_thread_tls_reset(&child->ctx);
    }
    return child;
}

proc_t* kfork(context_t* ctx, int32_t type) {
    proc_t* cproc = get_current_proc();
    proc_t* child = kfork_raw(ctx, type, cproc);
    /* task table or stack memory exhausted: the call fails */
    if(child == NULL)
        return NULL;
    core_attach(child);

    /*
     * Process forks completed by the core daemon remain CREATED here.
     * sys_fork parks parent and child before publishing KEV_PROC_CREATED;
     * the daemon clones their userspace metadata and wakes them afterward.
     * Threads and early-boot process forks are readied directly.
     */
    if(!(_core_proc_ready && child->info.type == TASK_TYPE_PROC))
        proc_ready(child);
    return child;
}

/*
 * Spawn one PARKED worker thread for a multi_task IPC server's pool,
 * pinned to the requesting client's core. It is created exactly like the
 * old per-request worker (ipc entry, extra_data, its own thread stack) but
 * is never made READY: it stays BLOCKed until a request is assigned to it
 * and it is woken, then it parks itself again after every SYS_IPC_END
 * instead of exiting. This avoids the per-request thread create/teardown
 * cost.
 * Returns the parked worker, or NULL when the proc table or the per-proc
 * thread stack slots are exhausted - the pool then simply stays short and
 * is refilled on later ipc calls.
 */
proc_t* proc_ipc_pool_spawn(proc_t* serv_proc, uint32_t core) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return NULL;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    if(server->entry == 0)
        return NULL;

    proc_t* worker = kfork_raw(NULL, TASK_TYPE_THREAD, serv_proc);
    if(worker == NULL)
        return NULL;

    if(worker->thread_stack_base == 0) { //no thread stack slot left
        proc_terminate(NULL, worker);
        return NULL;
    }

    /*
     * Pin the worker to the requesting client's core so the request is
     * served where the client runs. A request NEVER crosses cores, so
     * there is no load-balanced attach fallback: an out-of-range core
     * fails the spawn (cannot happen for a running client).
     */
    if(core >= _sys_info.cores) {
        proc_terminate(NULL, worker);
        return NULL;
    }
    worker->info.core = core;

    worker->ctx.pc = server->entry;
    worker->ctx.lr = server->entry;
    worker->ctx.gpr[1] = server->extra_data;
    /* gpr[0] (ipc uid) and sp are (re)set per request at assignment time */
    worker->info.state = BLOCK; //parked until a request is assigned
    return worker;
}

/*
 * Park a multi_task IPC pool worker after it finished serving a request:
 * flip it RUNNING->BLOCK (keeping its proc slot and thread stack), wake
 * any clients blocked on the pool, and switch away. A later request
 * rewrites the worker's saved context and wakes it instead of spawning a
 * fresh thread.
 *
 * The BLOCK transition happens under the same server lock the pool
 * assignment and the pool wait-queue re-check use, and BEFORE the wakeup:
 * a retrying client either already observes this worker idle or is queued
 * and gets woken below - it cannot slip in between and strand.
 *
 * The switch-away is a REAL-TIME RETURN: when the client waiting for this
 * request's reply is runnable on the current core (the common case - pool
 * workers are pinned to the requesting client's core), the cpu is handed
 * straight back to it, thread or process alike, mirroring the dispatch
 * switch in proc_ipc_call(); anything else keeps the FIFO schedule.
 */
void proc_ipc_pool_park(context_t* ctx, proc_t* worker, proc_t* serv_proc, proc_t* wake_client) {
    if(worker == NULL || serv_proc == NULL || serv_proc->space == NULL)
        return;
    ipc_server_t* server = &serv_proc->space->ipc_server;

    proc_ipc_server_lock(server);
    proc_lock_enter();
    worker->block_by = 0;
    worker->wake_by = 0;
    worker->wake_pending = 0;
    proc_unready_locked(worker, BLOCK);
    proc_lock_leave();
    /* stamp idle start so the 1Hz shrink sweep can retire extra members */
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(server->pool[i].pid == worker->info.pid &&
                server->pool[i].uuid == worker->info.uuid) {
            server->pool[i].idle_sec = _kernel_info.uptime_sec;
            break;
        }
    }
    /* The worker is already parked. A later enqueue must recheck worker
     * availability under this same lock, so an empty queue needs no wake. */
    bool has_waiters = server->wait_head != NULL;
    proc_ipc_server_unlock(server);

    if(has_waiters)
        proc_ipc_wakeup(serv_proc); //let blocked callers reach the idle worker
    if(wake_client != NULL)
        proc_wakeup(wake_client);

    if(worker == get_current_proc())
        proc_account_pause_current();

    /*
     * Hand the cpu straight back to the client waiting for the reply when
     * it is runnable on the current core. proc_wakeup() above normalized
     * any live blocked client to READY and left terminated ones untouched,
     * so the READY check also filters out dead clients; a remote client
     * was already kicked via its own core's queue by the wakeup.
     * proc_switch() handles thread and process clients the same and the
     * worker resumes right here when it is re-woken for a later request,
     * exactly as with schedule().
     */
    if(wake_client != NULL &&
            wake_client->info.core == get_core_id() &&
            wake_client->info.state == READY) {
        proc_switch(ctx, wake_client, true);
    }
    else {
        schedule(ctx);
    }

    /*
     * Woken. Normally a new request was bound to this worker (its ctx was
     * rewritten). If the idle-shrink sweep quit-marked this member instead
     * (idle beyond IPC_TASK_SELF_QUIT_TIMEOUT, pool above MIN_NUM), drop
     * the pool slot and terminate - the proc slot and thread stack are
     * released by the funeral, and a later request simply grows the pool
     * again when needed.
     */
    bool quitting = false;
    proc_ipc_server_lock(server);
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(server->pool[i].pid == worker->info.pid &&
                server->pool[i].uuid == worker->info.uuid) {
            quitting = (server->pool[i].quit != 0);
            if(quitting) {
                server->pool[i].pid = 0;
                server->pool[i].uuid = 0;
                server->pool[i].idle_sec = 0;
                server->pool[i].quit = 0;
            }
            break;
        }
    }
    proc_ipc_server_unlock(server);
    if(quitting) {
        /*
         * This member's pool slot (and, via the funeral, its thread
         * stack) is about to free up - a client parked on the server
         * wait queue because its own core had no worker may now be able
         * to grow one there. Requests never cross cores, so without
         * this kick such a waiter would sit until a foreign-core park
         * happened to wake it.
         */
        proc_ipc_wakeup(serv_proc);
        proc_exit(ctx, worker, 0); //never returns
        return;
    }

    /*
     * Re-arm the parked frame so the worker ALWAYS re-enters the server
     * entry when it is next scheduled. EwokOS resumes a woken task in
     * USERSPACE at its saved ctx.pc (the scheduler's proc_switch() loads
     * worker->ctx and the trap epilogue iretq's into it) - it never re-enters
     * this kernel function. proc_switch()/schedule() above saved the live
     * frame, whose pc is the userspace instruction right after the worker's
     * SYS_IPC_END syscall. Leaving that as the resume point is fatal: a worker
     * woken WITHOUT a fresh bind (the idle-shrink quit wake from
     * renew_kernel_sec(), or any spurious/node wake) would resume there, fall
     * off the end of the userspace ipc handler and execute its `ret` - but a
     * pool worker was launched straight onto a bare stack top with no return
     * address pushed, so the `ret` pops garbage and jumps to an unmapped pc
     * (the deterministic pc=0x47 vfsd/sdfsd crash).
     *
     * Pointing ctx.pc back at the entry with uid 0 makes any such wake re-run
     * the handler: ipc_get_info(0) fails (proc_ipc_serving_task rejects uid 0),
     * the handler calls SYS_IPC_END again and re-parks - and the quitting check
     * above then sees the shrink quit mark and exits cleanly. A real bind
     * overwrites this frame with the request's uid before the worker runs.
     *
     * This also covers the lost-bind race (SMP): a request bound between the
     * BLOCK transition and the frame save had its rewrite clobbered by the
     * save; re-arming from worker->ipc_task restores it. `ctx` (the trap frame)
     * now holds the NEXT task, so it is patched only when the scheduler
     * re-picked THIS worker - patching it otherwise would launch an unrelated
     * task at the server entry on this worker's stack.
     */
    proc_ipc_server_lock(server);
    ipc_task_t* ipc = worker->ipc_task;
    ewokos_addr_t entry = server->entry;
    ewokos_addr_t stack = ALIGN_DOWN(worker->thread_stack_base +
            THREAD_STACK_PAGES*PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
    /* same torn-frame hazard as ipc_pool_bind_locked(): the frame write
     * must be serialized against proc_switch()'s memcpy under proc lock. */
    proc_lock_enter();
    worker->ctx.pc = entry;
    worker->ctx.lr = entry;
    worker->ctx.gpr[0] = (ipc != NULL) ? ipc->uid : 0;
    worker->ctx.gpr[1] = server->extra_data;
    worker->ctx.sp = stack;
    if(worker == get_current_proc()) {
        ctx->pc = entry;
        ctx->lr = entry;
        ctx->gpr[0] = (ipc != NULL) ? ipc->uid : 0;
        ctx->gpr[1] = server->extra_data;
        ctx->sp = stack;
    }
    proc_lock_leave();
    proc_ipc_server_unlock(server);

    if(worker == get_current_proc())
        proc_account_resume_current();
}

int32_t get_procs_num(void) {
    int32_t res = 0;
    uint32_t i;
    proc_lock_enter();
    for(i=0; i<_kernel_config.max_task_num; i++) {
        if(_task_table[i] != NULL &&
                _task_table[i]->info.state != UNUSED &&
                _task_table[i]->info.state != ZOMBIE)  {
            if(!_task_table[i]->is_core_idle_proc)
                res++;
        }
    }
    proc_lock_leave();
    return res;
}

int32_t get_procs(int32_t num, procinfo_t* procs) {
    if(procs == NULL)
        return -1;
    /* procs is a user buffer of num entries the kernel writes into: every
       page of it must be writable user memory. No more than max_task_num
       entries can ever be filled, so that also bounds the range walked. */
    if(num < 0)
        return -1;
    if((uint32_t)num > _kernel_config.max_task_num)
        num = (int32_t)_kernel_config.max_task_num;
    if(!user_write_ok(proc_get_proc(get_current_proc()),
            (ewokos_addr_t)procs, (ewokos_addr_t)num * sizeof(procinfo_t)))
        return -1;

    proc_lock_enter();
    proc_refresh_runtime_stats_internal(false, true, proc_account_now_usec());
    int32_t j = 0;
    uint32_t i;
    for(i=0; i<_kernel_config.max_task_num && j<(num); i++) {
        proc_t* p = _task_table[i];
        if(p != NULL &&
                p->info.state != UNUSED &&
                p->info.state != ZOMBIE &&
                !p->is_core_idle_proc) {
            memcpy(&procs[j], &p->info, sizeof(procinfo_t));
            procs[j].heap_size = (p->space != NULL) ? p->space->heap_size : 0;
            j++;
        }
    }
    proc_lock_leave();
    return j;
}

int32_t get_proc(int32_t pid, procinfo_t *info) {
    /* info is a user buffer the kernel writes sizeof(procinfo_t) into: it
       must be writable user memory (NULL included) */
    if(!user_write_ok(proc_get_proc(get_current_proc()), (ewokos_addr_t)info, sizeof(procinfo_t)))
        return -1;
    proc_lock_enter();
    proc_t* proc = (pid >= 0 && pid < _kernel_config.max_task_num) ?
        _task_table[pid] : NULL;
    if(proc == NULL || proc->info.state == UNUSED) {
        proc_lock_leave();
        return -1;
    }

    proc_refresh_runtime_stats_internal(false, true, proc_account_now_usec());
    memcpy(info, &proc->info, sizeof(procinfo_t));
    info->heap_size = (proc->space != NULL) ? proc->space->heap_size : 0;
    proc_lock_leave();
    return 0;
}

int32_t proc_get_root_pid_visible(int32_t pid) {
    int32_t result = -1;
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    proc_t* proc = cproc;
    if(cproc == NULL) {
        proc_lock_leave();
        return -1;
    }
    if(pid >= 0)
        proc = proc_get(pid);
    if(proc == NULL) {
        proc_lock_leave();
        return -1;
    }
    if(cproc->info.uid > 0 && cproc->info.uid != proc->info.uid) {
        proc_lock_leave();
        return -1;
    }
    proc_t* root = proc_get_proc(proc);
    if(root != NULL)
        result = root->info.pid;
    proc_lock_leave();
    return result;
}

int32_t proc_get_current_thread_id_safe(void) {
    int32_t pid = -1;
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    if(cproc != NULL)
        pid = cproc->info.pid;
    proc_lock_leave();
    return pid;
}

int32_t proc_get_current_uid_safe(void) {
    int32_t uid = -1;
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    if(cproc != NULL)
        uid = cproc->info.uid;
    proc_lock_leave();
    return uid;
}

int32_t proc_get_current_gid_safe(void) {
    int32_t gid = -1;
    proc_lock_enter();
    proc_t* cproc = get_current_proc();
    if(cproc != NULL)
        gid = cproc->info.gid;
    proc_lock_leave();
    return gid;
}

int32_t proc_get_cmd_safe(int32_t pid, char* cmd, int32_t sz) {
    if(cmd == NULL || sz <= 0)
        return -1;
    proc_lock_enter();
    proc_t* proc = proc_get(pid);
    if(proc == NULL) {
        proc_lock_leave();
        return -1;
    }
    sstrncpy(cmd, proc->info.cmd, sz);
    proc_lock_leave();
    return 0;
}

int32_t proc_get_ready_ping_safe(int32_t pid) {
    int32_t ret = -1;
    proc_lock_enter();
    proc_t* proc = proc_get_proc(proc_get(pid));
    if(proc != NULL && proc->space->ready_ping)
        ret = 0;
    proc_lock_leave();
    return ret;
}

int32_t proc_get_core_pid_safe(void) {
    int32_t pid;
    proc_lock_enter();
    pid = _core_proc_pid;
    proc_lock_leave();
    return pid;
}

void proc_set_core_pid_safe(int32_t pid) {
    proc_lock_enter();
    _core_proc_pid = pid;
    proc_lock_leave();
}

static int32_t renew_sleep_counter(uint32_t usec) {
    proc_lock_enter();
    uint32_t i;
    int32_t res = -1;
    for(i=0; i<_kernel_config.max_task_num; i++) {
        proc_t* proc = _task_table[i];
        if(proc == NULL)
            continue;

        if(proc->info.state == SLEEPING) {
            proc->sleep_counter -= usec;
            if(proc->sleep_counter <= 0) {
                proc->sleep_counter = 0;
                proc_ready(proc);
                proc_kick_ready_core(proc);
                res = 0;
            }
        }
        else if(proc->info.state == BLOCK && proc->sleep_counter > 0) {
            /*
             * Timed poll-block (proc_block_by_timeout): the deadline rides
             * sleep_counter while the state stays BLOCK. Expiry releases
             * the block exactly like a wake would; token wakes that arrive
             * first cancel the counter in proc_wakeup_by().
             */
            proc->sleep_counter -= usec;
            if(proc->sleep_counter <= 0) {
                proc->sleep_counter = 0;
                proc->block_by = 0;
                proc_ready(proc);
                proc_kick_ready_core(proc);
                res = 0;
            }
        }
    }
    proc_lock_leave();
    return res;
}

static int32_t renew_interrupt_counter(uint32_t usec) {
    proc_lock_enter();
    int32_t res = -1;
    queue_item_t* it = _interrupt_timeout_queue.head;
    while(it != NULL) {
        queue_item_t* next = it->next;
        proc_t* proc = (proc_t*)it->data;
        if(proc == NULL ||
                proc->info.state == UNUSED || proc->info.state == ZOMBIE ||
                proc->space == NULL ||
                proc->space->interrupt.state == INTR_STATE_IDLE) {
            proc_untrack_interrupt_timeout(proc);
            it = next;
            continue;
        }
        /*
         * Only age the handler while it is actually runnable. When it is
         * BLOCK/SLEEPING/WAIT it is legitimately parked on a nested IPC reply,
         * a sleep, or a wait - not a runaway. Force-aborting it here would
         * orphan the in-flight nested IPC and break recovery of the IPC that
         * the interrupt issued, so freeze (reset) the watchdog while parked.
         * A genuinely stuck nested call is reclaimed by that call's own IPC
         * timeout, which keeps running because the nested server is not parked.
         */
        if(proc->info.state == BLOCK ||
                proc->info.state == SLEEPING ||
                proc->info.state == WAIT) {
            proc->space->interrupt.counter = 0;
            it = next;
            continue;
        }
        proc->space->interrupt.counter += usec;
        if(proc->space->interrupt.counter >= INTERRUPT_TIMEOUT_USEC) {
            printf("interrupt timeout: %d , %d\n", proc->space->interrupt.interrupt, proc->info.pid);
            proc_interrupt_timeout(proc);
            res = 0;
        }
        it = next;
    }
    proc_lock_leave();
    return res;
}

/*
 * Watchdog for multi_task servers: every in-flight slot has its own
 * worker thread, so age (or freeze) each task independently instead of
 * looking at the queue head only.
 */
static int32_t renew_ipc_multi_counter(proc_t* proc, uint32_t usec) {
    ipc_server_t* server = &proc->space->ipc_server;
    int32_t res = -1;

    for(int32_t i = 0; i < IPC_CTX_MAX; i++) {
        ipc_task_t* ipc = &server->tasks[i];
        if(ipc->uid == 0 || ipc->state == IPC_IDLE)
            continue;

        proc_t* worker = proc_get(ipc->handler_pid);
        if(worker == NULL || worker->info.uuid != ipc->handler_uuid) {
            //worker vanished without closing the request
            proc_ipc_task_abort(proc, ipc);
            res = 0;
            continue;
        }

        /*
         * Same policy as the single-task path below: freeze the counter
         * while the worker is parked on a nested IPC/sleep/wait or the
         * server is preempted by an interrupt - those are legitimate,
         * recoverable stalls. Only a continuous runnable stall times out.
         */
        if(proc->space->interrupt.state == INTR_STATE_WORKING ||
                worker->info.state == BLOCK ||
                worker->info.state == SLEEPING ||
                worker->info.state == WAIT) {
            ipc->counter = 0;
            continue;
        }

        ipc->counter += usec;
        if(ipc->counter >= IPC_TIMEOUT_USEC) {
            proc_t* client = proc_get(ipc->client_pid);
            printf("ipc(multi) timeout: uid:%u clt:%d(%s), srv:%d(%s), worker:%d, call:%d/0x%x\n",
                    ipc->uid,
                    ipc->client_pid,
                    client ? client->info.cmd : "?",
                    proc->info.pid,
                    proc->info.cmd,
                    worker->info.pid,
                    ipc->call_id,
                    ipc->call_id);
            proc_ipc_task_abort(proc, ipc);
            res = 0;
        }
    }

    if(proc_ipc_task_count(proc) == 0)
        proc_untrack_ipc_timeout(proc);
    return res;
}

static int32_t renew_ipc_counter(uint32_t usec) {
    proc_lock_enter();
    int32_t res = -1;
    queue_item_t* it = _ipc_timeout_queue.head;
    while(it != NULL) {
        queue_item_t* next = it->next;
        proc_t* proc = (proc_t*)it->data;
        if(proc == NULL ||
                proc->info.state == UNUSED || proc->info.state == ZOMBIE ||
                proc->space == NULL) {
            proc_untrack_ipc_timeout(proc);
            it = next;
            continue;
        }

        if(proc->space->ipc_server.multi_task) {
            if(renew_ipc_multi_counter(proc, usec) == 0)
                res = 0;
            it = next;
            continue;
        }

        ipc_task_t* ipc = proc_ipc_get_task(proc);
        if(ipc == NULL || ipc->state == IPC_IDLE) {
            proc_untrack_ipc_timeout(proc);
            it = next;
            continue;
        }

        /*
         * Do not age the in-flight service task while the server is preempted
         * by an interrupt (INTR_STATE_WORKING) or is itself parked on a nested
         * IPC/sleep/wait. Those are legitimate, recoverable stalls: aborting
         * the ctask here would drop the client's reply just because an
         * interrupt ran during the service. Freeze (reset) the counter so the
         * timeout only measures a continuous runnable service stall.
         */
        if(proc->space->interrupt.state == INTR_STATE_WORKING ||
                proc->info.state == BLOCK ||
                proc->info.state == SLEEPING ||
                proc->info.state == WAIT) {
            ipc->counter = 0;
            it = next;
            continue;
        }

        ipc->counter += usec;
        if(ipc->counter >= IPC_TIMEOUT_USEC) {
            proc_t* client = proc_get(ipc->client_pid);
            printf("ipc timeout: uid:%u clt:%d(%s), srv:%d(%s), call:%d/0x%x\n",
                    ipc->uid,
                    ipc->client_pid,
                    client ? client->info.cmd : "?",
                    proc->info.pid,
                    proc->info.cmd,
                    ipc->call_id,
                    ipc->call_id);
            proc_ipc_timeout(proc);
            res = 0;
        }
        it = next;
    }
    proc_lock_leave();
    return res;
}

static int32_t renew_priority_counter(uint32_t usec) {
    (void)usec;
    proc_lock_enter();
    queue_item_t* it = _priority_update_queue.head;
    while(it != NULL) {
        queue_item_t* next = it->next;
        proc_t* proc = (proc_t*)it->data;
        if(proc == NULL || proc->info.state == UNUSED || proc->info.state == ZOMBIE ||
                (proc->info.state != RUNNING && proc->info.state != READY)) {
            proc_untrack_priority_update(proc);
            it = next;
            continue;
        }
        if(proc->priority_count > 0)
            proc->priority_count--;

        if(proc->priority_count > 0) {
            it = next;
            continue;
        }

        if(proc->info.state == READY) {
            /* The destination already has a pending wake. A timer requeue
             * would steal the inbox node and send another IPI. */
            if(!queue_linked_on(&proc->ready_item, &_mail_inbox[proc->info.core]))
                proc_ready(proc);
        }
        else if(proc->info.state == RUNNING &&
                get_current_core_proc(proc->info.core) == proc) {
            proc->priority_count = proc->mb_boosted ? proc->mb_priority : proc->info.priority;
        }
        it = next;
    }
    proc_lock_leave();
    return 0;
}

static uint32_t _fine_cnt_hz = 0xffffffffU;  /* 0xffffffff = not probed yet */
static uint64_t _fine_nsec_q32 = 0;
static uint32_t _fine_period_usec = 0;

/*
 * Release barrier for the vsyscall publication below. A plain compiler
 * barrier is not enough here: the page is read by userland on *other* cores,
 * and on aarch64/arm/riscv stores to normal shareable memory may become
 * visible out of order. Without this a reader on core 2 can observe the new
 * (even) seq while base_cnt still holds the previous tick's sample; the
 * interpolation then divides a too-large counter delta and the user-visible
 * clock reads AHEAD of real time, which makes nanosleep() return early.
 * Runs once per tick, so a full fence is cheap enough to stay portable.
 */
#define VSYSCALL_STORE_BARRIER() __sync_synchronize()

/*
 * Republish the vsyscall page: the tick-quantized uptime plus the sub-tick
 * interpolation base libc needs for nanosecond timestamps (see
 * vsyscall_fine_clock_t in <sysinfo.h>).
 *
 * usec_gap is the measured tick period, published so libc can reserve exactly
 * one tick of spin slack when a precise sleep is longer than the spin window;
 * it is measured rather than derived from _kernel_config.timer_freq because
 * not every BSP honours that setting.
 *
 * fine_cnt/fine_hz are sampled by the caller (irq_do_timer0) immediately
 * after timer_read_sys_usec() rather than read here. The pair
 * (uptime_usec, base_cnt) defines a fixed offset between the published clock
 * and real time, and libc inherits that offset until the next tick republishes
 * it. Sampling here instead would put everything this handler ran in between
 * into the offset - and once a second that includes renew_kernel_sec(), which
 * walks the whole task table. The offset would then swing by hundreds of
 * microseconds from tick to tick, and since the user clock tracks
 * real_time - offset, a shrinking offset makes it jump FORWARD. Sampling at
 * the top of the handler bounds the skew to a few instructions.
 */
static void renew_vsyscall_info(uint32_t usec_gap, uint64_t fine_cnt, uint32_t fine_hz) {
    if(_kernel_info.vsyscall_info == NULL)
        return;

    vsyscall_info_t* v = _kernel_info.vsyscall_info;
    /*
     * Latch once: base_cnt is derived from this value and published alongside
     * it, so the two must come from the same read. irq_do_timer0 stores
     * uptime_usec before calling in and runs only on core 0, so it cannot move
     * under us here - but reading it twice would silently depend on that.
     */
    uint64_t uptime_usec = _kernel_info.uptime_usec;
    uint64_t base_cnt = fine_cnt;

    if(fine_hz != _fine_cnt_hz) {
        _fine_cnt_hz = fine_hz;
        /*
         * 2^32 * 1e9 == 4.29e18, which fits in uint64, so the reciprocal is a
         * single 64-bit divide computed once per platform rather than on every
         * userland clock read.
         */
        _fine_nsec_q32 = (fine_hz != 0) ? ((0x100000000ULL * 1000000000ULL) / fine_hz) : 0;
        _fine_period_usec = fine_clock_period_usec(fine_hz);
    }

    /* Align the pair at an integral counter/usec boundary.  Truncating
     * 19.2 MHz to 19 ticks/us rejects alignment and re-latches a varying
     * sub-microsecond sampling lag every tick.  QCOM8GEN3 instead uses 5 us/96
     * ticks; integer-MHz platforms retain their original 1 us boundary. */
    fine_clock_anchor(fine_hz, _fine_period_usec, &uptime_usec, &base_cnt);

    uint32_t seq = v->fine.seq;
    v->fine.seq = seq | 1u;
    VSYSCALL_STORE_BARRIER();

    /*
     * Everything a reader interpolates from goes inside the lock, including
     * hz/q32/tick_usec. Publishing those outside lets a reader pair a new
     * fine_cnt_hz with a half-updated reciprocal.
     *
     * kernel_usec is stored BEFORE the base_cnt paired with it, so a reader
     * that somehow straddles the two sees the older usec with the newer base
     * and reports a time slightly BEHIND real - a deadline is then met a hair
     * late rather than early. Reversing the two would let sleepers wake short,
     * which is the failure that actually breaks bit-banged bus timings.
     */
    v->fine.fine_cnt_hz = fine_hz;
    v->fine.nsec_q32_hi = (uint32_t)(_fine_nsec_q32 >> 32);
    v->fine.nsec_q32_lo = (uint32_t)(_fine_nsec_q32 & 0xffffffffULL);
    if(usec_gap > 0 && usec_gap < 1000000)
        v->fine.tick_usec = usec_gap;
    v->kernel_usec = uptime_usec;
    v->fine.base_cnt = base_cnt;

    VSYSCALL_STORE_BARRIER();
    v->fine.seq = seq + 2u;
}

int32_t renew_kernel_tic(uint32_t usec, uint64_t fine_cnt, uint32_t fine_hz) {
    renew_vsyscall_info(usec, fine_cnt, fine_hz);
    renew_priority_counter(usec);
    renew_interrupt_counter(usec);
    renew_ipc_counter(usec);
    mailbox_tick(_kernel_info.uptime_usec);
    return renew_sleep_counter(usec);	
}

void renew_kernel_sec(void) {
    proc_zombie_funeral(false);
    proc_refresh_runtime_stats();
    /*
     * Retire multi_task IPC pool members that sat parked and idle long
     * enough (an idle pool drains back to its default empty state).
     */
    for(uint32_t i = 0; i < _kernel_config.max_task_num; i++) {
        proc_t* proc = _task_table[i];
        if(proc != NULL &&
                proc->info.type == TASK_TYPE_PROC &&
                proc->info.state != UNUSED &&
                proc->info.state != ZOMBIE &&
                proc->space != NULL &&
                proc->space->ipc_server.multi_task)
            proc_ipc_pool_shrink(proc);
    }
    uint64_t now_usec = proc_account_now_usec();
    if(now_usec - _run_window_start_usec >=
            ((uint64_t)KERNEL_PROC_RUN_RECOUNT_SEC * 1000000ULL)) {
        for(uint32_t i=0; i<_kernel_config.max_task_num; i++) {
            proc_t* proc = _task_table[i];
            if(proc == NULL)
                continue;
            if(proc->info.state != UNUSED && proc->info.state != ZOMBIE) {
                proc->run_usec_counter = 0;
                proc->info.run_usec = 0;
                if(proc->run_accounting_active)
                    proc->run_last_start_usec = now_usec;
            }
        }
        _run_window_start_usec = now_usec;
    }
}

proc_t* proc_get_proc(proc_t* proc) {
    while(proc != NULL) {
        if(proc->info.type == TASK_TYPE_PROC)
            return proc;
        proc = proc_get(proc->info.father_pid);
    }
    return NULL;
}

int32_t get_proc_pid(int32_t pid) {
    proc_t* p = proc_get_proc(proc_get(pid));
    if(p == NULL)
        return pid;
    return p->info.pid;
}

/*
 * Resolve the task that issued an IPC, gated by the uuid captured when the
 * task was recorded as the client. pid slots are reused after a task exits,
 * so proc_get(ipc->client_pid) alone can return a completely unrelated
 * process that now owns that reused slot. Waking/mutating that stale target
 * (e.g. the generic proc_wakeup() in sys_ipc_end) spuriously releases an
 * unrelated blocked process - this is how a tty input IPC could wake an
 * sshd socket write block. The uuid check ensures the slot is still the
 * SAME task that made the call.
 */
proc_t* proc_ipc_get_client(ipc_task_t* ipc) {
    if(ipc == NULL || ipc->client_pid < 0)
        return NULL;
    proc_t* client = proc_get(ipc->client_pid);
    if(client == NULL)
        return NULL;
    if(ipc->client_uuid != 0 && client->info.uuid != ipc->client_uuid)
        return NULL;
    return client;
}

/*
 * Select the reply slot for the client's CURRENTLY executing context. An
 * interrupt handler runs with its own dedicated ipc_res, so an IPC it issues
 * never collides with the main context's outstanding IPC-as-client request
 * that is parked while the handler runs. Used by sys_ipc_call/sys_ipc_get_return.
 *
 * The interrupt slot belongs to the process's MAIN context alone: interrupt
 * handlers are only ever injected into TASK_TYPE_PROC contexts (proc_switch),
 * while space->interrupt.state is process-wide. A THREAD issuing an IPC while
 * its process's main context happens to sit inside an interrupt handler is
 * still a plain task-context caller: its reply belongs in its own per-task
 * ipc_res, never in the shared interrupt slot (which it would otherwise
 * clobber, and which the handler's own reply would then overwrite).
 */
ipc_res_t* proc_cur_ipc_res(proc_t* proc) {
    if(proc == NULL)
        return NULL;
    if(proc->info.type == TASK_TYPE_PROC &&
            proc->space != NULL &&
            proc->space->interrupt.state == INTR_STATE_WORKING)
        return &proc->space->interrupt.ipc_res;
    return &proc->ipc_res;
}

/*
 * Select the reply slot a given ipc task must deliver into. Used by the
 * server side (sys_ipc_set_return) and by the abort/timeout paths when
 * clearing the client.
 *
 * While a signal/ipc handler runs on the client's main context, the slot of
 * the flow underneath is parked in that handler's snapshot (see
 * proc_ipc_res_park), so a request issued before the handler came in is
 * looked up there first by its uid. Otherwise it is the slot of the context
 * that issued the call: the interrupt slot or the task's own.
 */
static inline bool proc_ipc_res_parked_for(saved_state_t* saved_state, ipc_res_t* saved_ipc_res, uint32_t uid) {
    return saved_state->ipc_res_parked != 0 &&
            saved_ipc_res->state != IPC_IDLE &&
            saved_ipc_res->uid == uid;
}

ipc_res_t* proc_ipc_client_res(proc_t* client, ipc_task_t* ipc) {
    if(client == NULL || ipc == NULL)
        return NULL;
    if(client->info.type == TASK_TYPE_PROC && client->space != NULL && ipc->uid != 0) {
        proc_space_t* space = client->space;
        if(proc_ipc_res_parked_for(&space->signal.saved_state, &space->signal.saved_ipc_res, ipc->uid))
            return &space->signal.saved_ipc_res;
        if(proc_ipc_res_parked_for(&space->ipc_server.saved_state, &space->ipc_server.saved_ipc_res, ipc->uid))
            return &space->ipc_server.saved_ipc_res;
    }
    if(ipc->client_intr && client->space != NULL)
        return &client->space->interrupt.ipc_res;
    return &client->ipc_res;
}

proc_t* kfork_core_halt(uint32_t core) {
    proc_t* cproc = _task_table[0];
    proc_t* child = kfork_raw(NULL, TASK_TYPE_PROC, cproc);
    if(child == NULL) {
        printf("Panic: no idle task for core %d!\n", core);
        return NULL;
    }
    child->info.core = core;
    _cpu_cores[core].idle_proc = child;
    child->is_core_idle_proc = true;
    arch_proc_idle_init(child);

    return child;
}
