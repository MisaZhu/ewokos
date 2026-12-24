#ifndef PROC_H
#define PROC_H

#include <kernel/ipc.h>
#include <kernel/signal.h>
#include <kernel/interrupt.h>
#include <kernel/kevqueue.h>
#include <kernel/rcu.h>
//#include <kernel/core.h>
#include <mm/mmu.h>
#include <mm/trunkmem.h>
#include <procinfo.h>
#include <sysinfo.h>
#include <cap.h>
#include <ipc_msg.h>
#include <stdbool.h>
#include <queue.h>


#define SHM_MAX 128
#define BLOCK_EVT_MAX 16

typedef struct {
	uint32_t event;
	uint32_t refs;
} proc_block_event_t;

#define THREAD_STACK_PAGES 64
#define STACK_PAGES 32

typedef struct {
	/* TLB tag of this space, assigned at creation (0 = none: the switch
	 * takes the full-flush path). Threads share their owner's space and
	 * hence its ASID. */
	uint32_t           asid;
	page_dir_entry_t*  vm;
	/* kalloc_contig run backing vm (vm may be aligned inside the run). */
	ewokos_addr_t      vm_run;
	uint32_t           vm_run_pages;

	ewokos_addr_t      malloc_base;
	ewokos_addr_t      rw_heap_base;
	ewokos_addr_t      heap_size;
	ewokos_addr_t      heap_used;
	int32_t            refs;
	bool               ready_ping;
	
	int32_t            shms[SHM_MAX];
    struct px_ref* px_refs;
    uint64_t region_maps, region_reuses;
    struct ipc_mem_object* ipc_buffers; /* owned by this space, never cloned */
    struct ipc_mem_object* ipc_borrows; /* temporary views, no ownership */
	proc_block_event_t block_events[BLOCK_EVT_MAX];

#if DL_WINDOW_SLOTS > 0
	/*
	 * Free/used bitmap of the DL_WINDOW_SLOT-sized slots this space has
	 * handed out inside [DL_WINDOW_BASE, DL_WINDOW_END) - see DL_WINDOW_* in
	 * <mm/mmu.h>. One bit per slot (256MB / 64KB = 4096 bits = 512 bytes);
	 * proc_init_space() memsets the whole space, so it starts empty. It is
	 * per space rather than per proc because threads share their owner's
	 * address space and therefore its window. Absent entirely when the
	 * target has no window, so nothing is added to a 32-bit proc_space_t.
	 */
	uint8_t            dl_slot_used[(DL_WINDOW_SLOTS + 7) / 8];
#endif

	ipc_server_t       ipc_server;
	signal_t           signal;
	proc_interrupt_t   interrupt;

	/*
	 * fork() from a thread: the child PROC resumes on a private copy of the
	 * calling thread's stack at the SAME VA (kmalloc_vm_clone), tracked here
	 * so exec can release it once the new image starts on the main stack.
	 * 0 for a normal proc. Thread stacks themselves need no per-space
	 * bookkeeping: each is an independent kmalloc_vm block.
	 */
	ewokos_addr_t     fork_stack_base;
	ewokos_addr_t     user_stack[STACK_PAGES];
    /* Owner SID captured at creation. Threads and exec retain the space;
     * fork creates a new one even when a task slot or ASID is recycled. */
    uint64_t process_id;

	/* Deferred-free link: the space outlives its task-table slot by one
	 * RCU grace period so a lockless reader holding an old proc pointer
	 * never dereferences recycled memory (see kernel/rcu.h). */
	rcu_head_t        rcu;
} proc_space_t;

/* One allocation-free synchronous mailbox transaction per task. */
struct mailbox_call {
    struct mailbox_call *next, **prev, *hash_next;
    struct mailbox_call *donor_next;
    uint32_t remaining_us, priority;
    uint32_t fraction; /* elapsed sub-us numerator, denominator CNTFRQ */
    bool synchronous, funded;
    uint64_t dispatched, service_start;
    bool embedded;
    struct st_proc* caller;
    struct st_proc* receiver;
    struct endpoint* ep;
    ipc_reply_t token;
    ewokos_addr_t value;
    uint64_t deadline;
    bool waiting, cancel_requested;
    struct ipc_mem_object* loan; /* exclusive until the first terminal transition */
    /* Byte storage avoids imposing cap_t's 16-byte alignment on kmalloc. */
    unsigned char grant[sizeof(cap_t)];
    ipc_packet_t* packet;
    int status; /* 0 pending, 1 replied, negative IPC_MSG_* failure */
};

typedef struct st_proc {
	procinfo_t        info;
	bool              is_core_idle_proc;
	/*
	 * The process that forked this one and may waitpid() it; -1 for none.
	 * info.father_pid cannot serve: a fork from a thread records the thread
	 * there, and SYS_DETACH clears it.
	 */
	int32_t           wait_owner_pid;

	uint32_t          priority_count;
	struct mailbox_call mb_call;
    struct mailbox_call *mb_donors;
    uint64_t mb_cpu_ticks, mb_start_ticks, mb_stamp;
    uint32_t mb_credit, mb_priority, mb_quota, mb_period;
    uint64_t mb_refill_at, mb_posted, mb_drained;
    unsigned mb_direction;
    bool mb_lent, mb_boosted, mb_urgent, mb_lock_wait;
	struct waiter*    mb_wait;
	unsigned          mb_live, mb_frame;
	/*
	 * Embedded links for the scheduler queues (ready queue of the task's
	 * core, interrupt/ipc watchdog lists, priority ageing list). Making a
	 * task ready or arming a watchdog must never depend on the kernel heap:
	 * an allocation failing there would lose the task for good.
	 */
	queue_item_t      ready_item;
	queue_item_t      interrupt_timeout_item;
	queue_item_t      ipc_timeout_item;
	queue_item_t      priority_item;
	/* lifecycle events for the core proc, see <kernel/kevqueue.h> */
	kev_proc_t        kev;
	ipc_res_t         ipc_res;
	ipc_queue_item_t  ipc_wait_item;
	struct st_proc*   ipc_waiting_on;
	/*
	 * multi_task IPC mode only: the ipc task this worker thread is currently
	 * serving (set by the kernel when the thread is spawned for a request).
	 * NULL for main proc contexts and non-IPC threads.
	 */
	ipc_task_t*       ipc_task;

	int64_t           sleep_counter; //sleep usec
	uint64_t          run_usec_counter; //runtime usec in current accounting window
	uint64_t          run_last_start_usec; //last runtime accounting start
	uint64_t          zombie_since_usec;
	int32_t           exit_code;      /* exit code passed to proc_exit, valid in ZOMBIE state */
	bool              run_accounting_active;

	proc_space_t*     space; //threads share the space from owner proc
	ewokos_addr_t     thread_stack_base;

	/*
	 * Node-scoped block/wake token. block_by is the VFS node id this proc is
	 * currently blocked on (0 = generic/tokenless block). wake_by records the
	 * token of a sticky wake that arrived before the proc actually blocked, so
	 * only a matching (or generic) block consumes it. This prevents a wakeup
	 * for one node from releasing a proc blocked on an unrelated node.
	 */
	ewokos_addr_t     block_by;
	ewokos_addr_t     wake_by;
	/*
	 * Sticky-wake presence flag. A wake that arrives while the proc is not yet
	 * BLOCK is latched in wake_by, but wake_by==0 is a VALID token (a generic
	 * IPC/signal wake) and is indistinguishable from "no wake pending". This
	 * flag records that SOME wake is pending regardless of its token, so the
	 * subsequent self-block can consume even a generic (token 0) wake instead
	 * of losing it.
	 */
	uint8_t           wake_pending;

	/*
	 * User-space thread-local storage base - TPIDR_EL0 on aarch64. The
	 * toolchain lowers every __thread / thread_local to libgcc's emulated
	 * TLS, whose per-task block libc hangs off this register, so it belongs
	 * to the task exactly like the register frame does. It is not part of
	 * context_t, which means proc_switch() has to move it by hand; without
	 * that every task of a process would read one shared copy of each
	 * thread_local. 0 until the task first touches one, and 0 for a freshly
	 * created task or a freshly loaded image.
	 */
	ewokos_addr_t     tls_base;

	/*
	 * Capability node and security id. The cnode holds every capability
	 * authorizing this proc's privileged operations (see kernel/cap.h);
	 * threads inherit a copy but checks always resolve to the owner proc.
	 * sid is a per-boot unique identity token a peer can validate before
	 * accepting a cross-proc cap grant.
	 */
	cnode_t           cnode;
	uint64_t          sid;

	context_t         ctx;

	/* Deferred-free link, see proc_space_t.rcu. Embedded so burying a task
	 * never depends on a heap allocation that could fail. */
	rcu_head_t        rcu;
} proc_t;

static inline uint64_t proc_process_id(const proc_t* proc) {
    return proc && proc->space ? proc->space->process_id : 0;
}

extern proc_t* get_current_core_proc(uint32_t core);
extern proc_t* get_current_proc(void);
extern bool _core_proc_ready;
extern int32_t _core_proc_pid;
extern uint32_t _ipc_uid;

extern int32_t procs_init(void);
/* proc_load_elf: the old image is already gone, the proc cannot continue */
#define PROC_LOAD_ELF_FATAL (-2)
extern int32_t proc_load_elf(proc_t *proc, const char* cmd, int32_t shm_id, uint32_t size);
extern int32_t proc_start(proc_t* proc, uint32_t entry);

/*
 * TLB tag of an address space: the ASID assigned at space creation (0 = none,
 * the kernel-vm value). Threads share their owner's space and hence its ASID.
 * Only aarch64 acts on it today; other archs ignore the value.
 */
static inline uint32_t proc_space_asid(const proc_space_t* space) {
	return space->asid;
}

/* make space->vm the live translation table on this core */
extern void proc_space_activate(proc_space_t* space);
extern proc_t* proc_get_next_ready(void);
extern proc_t* proc_get_core_ready(uint32_t core_id);
extern void    proc_switch_multi_core(context_t* ctx, proc_t* to, uint32_t core);
extern void    proc_switch(context_t* ctx, proc_t* to, bool quick);
extern void    set_current_proc(proc_t* proc);
extern void    proc_bind_core(context_t* ctx, int32_t target);

extern void    proc_map_page(page_dir_entry_t *vm, ewokos_addr_t vaddr, ewokos_addr_t paddr, uint32_t permissions);
extern void    proc_unmap_page(page_dir_entry_t *vm, ewokos_addr_t vaddr);

/*
 * Arch hooks used by the common proc.c so it stays free of architecture #if
 * macros. Weak defaults live in proc.c; aarch64 provides strong overrides in
 * kernel/platform/aarch64/arch/common/src/proc_arch.c.
 *   - carry the user thread register (TLS base) across a context switch;
 *     platforms without such a register read 0 / write nothing.
 *   - mark freshly mapped pages execute-never; platforms without a per-page
 *     UXN/XN bit do nothing. arch_mark_pte_noexec is the primitive (used by
 *     the anonymous-mapping window's W^X pass) and arch_mark_stack_pte_noexec
 *     is the stack-specific name the fault/stack-growth paths already use.
 *   - map `page` into to_vm at `vaddr` carrying the permissions the matching
 *     entry in from_vm already has, for fork's deep copy of the window;
 *     returns non-zero when the mapping could not be built, and the caller
 *     then owns `page` and must free it.
 */
extern ewokos_addr_t arch_proc_tls_base_read(void);
extern void          arch_proc_tls_base_write(ewokos_addr_t v);
/* Clear the user TLS base carried in a freshly cloned thread context. A new
 * thread must start with its own thread_locals, not the creator's: on archs
 * that save the thread register in the trap frame (riscv tp) the kfork context
 * copy would otherwise hand the child the parent's emutls block, which the
 * child then frees on exit. Archs that move TLS via proc_switch hooks instead
 * (aarch64) leave tls_base zeroed at alloc and need nothing here. */
extern void          arch_proc_thread_tls_reset(context_t* ctx);
extern bool          arch_proc_heap_shrink_enabled(void);
extern bool          arch_proc_heap_release_enabled(void);
extern void          arch_proc_idle_init(proc_t* proc);
extern void          arch_mark_pte_noexec(page_dir_entry_t* vm, ewokos_addr_t vaddr);
extern void          arch_mark_stack_pte_noexec(page_dir_entry_t* vm, ewokos_addr_t vaddr);
extern int32_t       arch_clone_pte_prot(page_dir_entry_t* to_vm, ewokos_addr_t vaddr,
		void* page, page_dir_entry_t* from_vm);

/*
 * Anonymous user-mapping window (DL_WINDOW_* in <mm/mmu.h>), the backing store
 * for SYS_MMAP_ANON / SYS_MPROTECT / SYS_MUNMAP. Implemented in src/mm/mmu.c;
 * every entry point takes a proc_space_t and runs with the kernel lock held.
 * Compiles to nothing on a target whose DL_WINDOW_SIZE is 0.
 */
extern ewokos_addr_t dl_window_alloc(proc_space_t* space, uint32_t size, uint32_t prot);
extern int32_t       dl_window_protect(proc_space_t* space, ewokos_addr_t vaddr,
		uint32_t size, uint32_t prot);
extern int32_t       dl_window_free(proc_space_t* space, ewokos_addr_t vaddr, uint32_t size);
/* Drop every mapping the space still holds in the window and free the backing
   pages. Must run BEFORE free_page_tables(), which frees the tables but not
   the pages they point at, and before an exec replaces the image. */
extern void          dl_window_release(proc_space_t* space);
/* fork: give the child its own copy of the parent's window. */
extern int32_t       dl_window_clone(proc_space_t* to, proc_space_t* from);

#ifdef ARCH_FPU_STATE_SIZE
/*
 * Arch FPU save/restore/init primitives (x86: fxsave/fxrstor in system.S),
 * operating on the context_t.fpu image. arch_fpu_init seeds a clean, valid
 * fxsave image into a zeroed buffer so a freshly created proc does not fxrstor
 * an all-zero (SSE-exceptions-unmasked) image. Only declared when the arch
 * carries an fpu image in its context_t.
 */
extern void          arch_fpu_save(void* state);
extern void          arch_fpu_restore(void* state);
extern void          arch_fpu_init(void* state);
#endif

extern void    proc_funeral(proc_t* proc);
extern void    proc_zombie_funeral(bool force);
extern void    proc_exit(context_t* ctx, proc_t *proc, int32_t res);
extern proc_t *proc_create(int32_t type, proc_t* parent);

extern void*   proc_malloc(proc_t* proc, int64_t size);
extern ewokos_addr_t proc_msize(proc_t* proc);
extern void    proc_free(proc_t* proc);
extern int32_t proc_release_mem(proc_t* proc, ewokos_addr_t addr, ewokos_addr_t size);

extern void    proc_block(context_t* text, proc_t* proc);
extern void    proc_block_by(context_t* ctx, proc_t* proc, ewokos_addr_t token);
extern void    proc_block_by_timeout(context_t* ctx, proc_t* proc, ewokos_addr_t token, uint32_t timeout_usec);
extern void    proc_wakeup(proc_t* proc);
extern void    proc_wakeup_by(proc_t* proc, ewokos_addr_t token);

/* Force-resume token: releases any scoped park (timeout/IRQ recovery). */
#define PROC_WAKE_FORCE ((ewokos_addr_t)0xFFFFFFFFu)
extern uint64_t proc_mailbox_runtime(proc_t* p);
extern void    proc_mailbox_remote(proc_t* p, unsigned direction);
extern void    proc_mailbox_notify(proc_t* p, unsigned direction);
extern bool    proc_irq_pause_and_drain(void);
extern unsigned proc_mailbox_load(unsigned core);
extern unsigned proc_mailbox_pending(unsigned core);
extern void    proc_mailbox_handoff(context_t* ctx, proc_t* caller, proc_t* receiver);
extern void    proc_park_clone(proc_t* proc, uint32_t token);
extern void    proc_waitpid(context_t* ctx, int32_t pid);
extern proc_t* proc_get(int32_t pid);
extern proc_t* proc_get_by_uuid(uint32_t uuid);
extern proc_t* proc_get_proc(proc_t* proc);
/* validate a user-supplied buffer [ptr, ptr+size) lies entirely in user VA
   (never kernel space) before the kernel dereferences it on the caller's
   behalf - see the definition in proc.c for the exact predicate */
extern bool    user_ptr_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size);
/* user_ptr_ok plus a page-table walk: the kernel can read (user_read_ok) or
   store to (user_write_ok) every byte without taking a fault it cannot
   repair. Lazily backed heap/stack pages are backed here. Use these, not
   user_ptr_ok, before the kernel itself dereferences a user pointer. */
extern bool    user_read_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size);
extern bool    user_write_ok(proc_t* proc, ewokos_addr_t ptr, ewokos_addr_t size);
extern int32_t user_strnlen(proc_t* proc, const char* str, uint32_t max);
extern int32_t arch_user_page_access(page_dir_entry_t* vm, ewokos_addr_t vaddr);
/* back / un-share one user page (demand paging and copy-on-write), irq.c */
extern int32_t proc_fault_in_page(proc_t* proc, ewokos_addr_t v_addr);
extern int32_t get_proc_pid(int32_t pid);
extern proc_t* proc_ipc_get_client(ipc_task_t* ipc);
extern ipc_res_t* proc_cur_ipc_res(proc_t* proc);
extern ipc_res_t* proc_ipc_client_res(proc_t* client, ipc_task_t* ipc);
extern proc_t* kfork_raw(context_t* ctx, int32_t type, proc_t* parent);
extern proc_t* kfork(context_t* ctx, int32_t type);
extern proc_t* kfork_core_halt(uint32_t core);
extern ewokos_addr_t thread_stack_alloc(proc_t* proc);
extern void    thread_stack_free(proc_t* proc, ewokos_addr_t base);
extern bool    proc_inject_stack_ready(proc_t* proc, ewokos_addr_t* stack);

extern int32_t get_procs_num(void);
extern int32_t get_procs(int32_t num, procinfo_t* procs);
extern int32_t get_proc(int32_t pid, procinfo_t *info);
extern int32_t proc_get_root_pid_visible(int32_t pid);
extern int32_t proc_get_current_thread_id_safe(void);
extern int32_t proc_get_current_uid_safe(void);
extern int32_t proc_get_current_gid_safe(void);
extern int32_t proc_get_cmd_safe(int32_t pid, char* cmd, int32_t sz);
extern int32_t proc_get_ready_ping_safe(int32_t pid);
extern int32_t proc_get_core_pid_safe(void);
extern void    proc_set_core_pid_safe(int32_t pid);
extern void    proc_refresh_runtime_stats(void);
extern void    proc_refresh_idle_runtime_stats(void);
extern void    proc_get_core_runtime_stats(uint32_t* core_procs, uint32_t* core_idles, uint32_t* core_kernels, uint32_t cores);
extern void    proc_budget_lock_wait(bool waiting);
extern void    proc_account_pause_current(void);
extern void    proc_account_resume_current(void);
extern void    proc_track_interrupt_timeout(proc_t* proc);
extern void    proc_untrack_interrupt_timeout(proc_t* proc);
extern void    proc_track_ipc_timeout(proc_t* proc);
extern void    proc_untrack_ipc_timeout(proc_t* proc);

/*
 * fine_cnt/fine_hz come from timer_fine_cnt() sampled by the caller
 * immediately after timer_read_sys_usec(); see renew_vsyscall_info() for why
 * the two clock reads must stay adjacent.
 */
extern int32_t renew_kernel_tic(uint32_t usec, uint64_t fine_cnt, uint32_t fine_hz);
extern void    renew_kernel_sec(void);
extern void    proc_usleep(context_t* ctx, uint32_t usec);
extern void    proc_ready(proc_t* proc);
extern int32_t proc_childof(proc_t* proc, proc_t* parent);

extern bool    proc_have_ready_task(uint32_t core);
extern void    proc_save_state(proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res);
extern void    proc_restore_state(context_t* ctx, proc_t* proc, saved_state_t* saved_state, ipc_res_t* saved_ipc_res);

extern void    proc_lock_enter(void);
extern void    proc_lock_leave(void);
#endif
