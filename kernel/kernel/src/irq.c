#include <dev/timer.h>
#include <kernel/irq.h>
#include <kernel/interrupt.h>
#include <kernel/system.h>
#include <kernel/schedule.h>
#include <kernel/kernel.h>
#include <kernel/proc.h>
#include <kernel/kevqueue.h>
#include <kernel/interrupt.h>
#include <kernel/core.h>
#include <kstring.h>
#include <signals.h>
#include <kernel/signal.h>
#include <kernel/hw_info.h>
#include <kernel/svc.h>
#include <kprintf.h>
#include <mm/kalloc.h>
#include <mm/mmu.h>
#include <stddef.h>
#include <stdint.h>
static uint64_t _irq_tic_last_usec = 0;
static uint32_t _irq_tic_second = 0;

static inline uint64_t irq_read_uptime_usec_stable(void) {
    volatile uint32_t* ticks32 = (volatile uint32_t*)&_kernel_info.uptime_usec;
    uint32_t hi1, lo, hi2;

    do {
        hi1 = ticks32[1];
        lo = ticks32[0];
        hi2 = ticks32[1];
    } while(hi1 != hi2);

    return ((uint64_t)hi1 << 32) | lo;
}

uint64_t irq_accounting_now_usec(void) {
    if(strstr(_sys_info.machine, "miyoo") == NULL)
        return timer_read_sys_usec();

    uint64_t base = irq_read_uptime_usec_stable();
    if(get_core_id() != 0)
        return base;

    uint64_t raw = timer_read_sys_usec();
    uint64_t last = _irq_tic_last_usec;
    if(raw > last)
        return base + (raw - last);
    return base;
}

static void dump_user_addr_words_internal(proc_t* proc, ewokos_addr_t addr, const char* tag) {
    ewokos_addr_t page_phy;
    uint32_t page_off;
    uint32_t avail;
    uint8_t* page_ptr;

    if(proc == NULL || proc->space == NULL) {
        return;
    }

    page_phy = resolve_phy_address(proc->space->vm, ALIGN_DOWN(addr, PAGE_SIZE));
    if(page_phy == 0) {
        printf("%s: addr=0x%llX not mapped\n", tag, (unsigned long long)addr);
        return;
    }
    page_ptr = (uint8_t*)(uintptr_t)P2V(page_phy);
    page_off = ((uint32_t)addr) & (PAGE_SIZE - 1);
    avail = PAGE_SIZE - page_off;

    arch_dump_addr_words(page_ptr, page_off, avail, tag);
}

void dump_user_addr_words(proc_t* proc, ewokos_addr_t addr, const char* tag) {
    if(tag == NULL) {
        tag = "user";
    }
    dump_user_addr_words_internal(proc, addr, tag);
}

void dump_user_fault_words(proc_t* proc, context_t* ctx) {
    if(proc == NULL || ctx == NULL) {
        return;
    }
    dump_user_addr_words_internal(proc, ctx->sp, "user_sp");
    if(ctx->pc != ctx->sp) {
        dump_user_addr_words_internal(proc, (ewokos_addr_t)ctx->pc, "user_pc");
    }
    if(ctx->lr != 0 && ctx->lr != ctx->pc && ctx->lr != ctx->sp) {
        dump_user_addr_words_internal(proc, (ewokos_addr_t)ctx->lr, "user_lr");
    }
}

#ifdef KERNEL_SMP

void ipi_enable_all(void) {
    uint32_t i;
    for(i=0; i<_sys_info.cores; i++) {
        ipi_enable(i);
    }
}

#endif

static inline void irq_do_raw(context_t* ctx, uint32_t irq) {
    //kprintf("irq_raw: 0x%x\n", irq);
    interrupt_send(ctx, irq);
}

static inline void irq_do_timer0(context_t* ctx) {
    uint64_t usec = timer_read_sys_usec();
    /*
     * Sample the free-running counter back-to-back with the usec it will be
     * published alongside. renew_vsyscall_info() hands userland the pair
     * (uptime_usec, base_cnt) and libc interpolates between ticks, so the skew
     * between these two reads becomes a fixed lag in the user-visible clock,
     * inherited until the next tick. That lag must not vary: renew_kernel_sec()
     * below walks the entire task table once a second, so a sample taken after
     * it lands hundreds of microseconds late and the clock then jumps FORWARD
     * by that much on the following tick. nanosleep() spins on this clock, so
     * the jump surfaces as an early return.
     */
    uint64_t fine_cnt = 0;
    uint32_t fine_hz = timer_fine_cnt(&fine_cnt);
    uint32_t usec_gap = usec - _irq_tic_last_usec;

    _irq_tic_last_usec = usec;
    _kernel_info.uptime_usec = usec;
    _irq_tic_second += usec_gap;

    if(_irq_tic_second >= 1000000) { //SEC_TIC sec
        _kernel_info.uptime_sec++;
        _irq_tic_second = 0;
        renew_kernel_sec();
    }
    renew_kernel_tic(usec_gap, fine_cnt, fine_hz);
    
    arch_irq_timer_ack();

    schedule(ctx);
}
/* Only opt in on platforms with a CPU-local IRQ claim, timer reload and
 * EOI. Other interrupt controllers still run entirely under kernel_lock. */
__attribute__((weak)) bool irq_local_timer_supported(void) {
    return false;
}

__attribute__((weak)) void irq_idle_timer_ack(void) {
    arch_irq_timer_ack();
}

__attribute__((weak)) void irq_idle_timer_restore(void) {
}

static inline void _irq_handler(uint32_t cid, context_t* ctx, uint32_t irq_raw) {
    uint32_t irq = irq_get_unified_arch(irq_raw);

    //handle irq
    if(irq > 0 && irq < IRQ_RAW_TOP) {
        irq_do_raw(ctx, irq);
    }
    else if(cid == 0 && irq == IRQ_TIMER0) {
        irq_do_timer0(ctx);
    }
    else if(irq == IRQ_TIMER0) {
        /*
         * Secondary-core local tick: preempt the running task so a CPU-bound
         * task cannot monopolize this core and starve its other ready tasks.
         * Global time accounting stays on the boot core; here we only ack the
         * per-core CNTV and reschedule (round-robin timeslice).
         */
        arch_irq_timer_ack();
        schedule(ctx);
    }
    else if(irq == IRQ_IPI) {
#ifdef KERNEL_SMP
        ipi_clear(get_core_id());
        __sync_synchronize();
#endif
    }
#ifdef KERNEL_SMP
    uint32_t core = get_core_id();
    if(_cpu_cores[core].need_resched != 0) {
        _cpu_cores[core].need_resched = 0;
        /* Both boot and secondary timer handlers already picked a task.
         * A second schedule here would rotate it out before user return. */
        if(irq != IRQ_TIMER0) {
            schedule(ctx);
        }
    }
#endif
    irq_eoi_arch(irq_raw);
}

inline void irq_handler(context_t* ctx) {
    __irq_disable();
    arch_irq_prologue(ctx);
    uint32_t cid = get_core_id();
    /* RCU expedited rendezvous park point, BEFORE the kernel lock: the
     * initiator holds that lock while compacting, so taking it first
     * would deadlock the rendezvous. No-op outside a rendezvous. */
    rcu_expedite_gate(cid);
    bool idle = proc_irq_pause_and_drain();
    bool local = cid && idle && irq_local_timer_supported();
    uint32_t raw = local ? arch_irq_raw(ctx) : 0;
    if(local && irq_get_unified_arch(raw) == IRQ_TIMER0 &&
            !_cpu_cores[cid].need_resched) {
        /* The idle CPU had no runnable work. A subsequent enqueue sets
         * need_resched and sends an IPI. Never clear that edge here. */
        irq_idle_timer_ack();
        irq_eoi_arch(raw);
    } else {
        if(cid) irq_idle_timer_restore();
        kernel_lock();
        _irq_handler(cid, ctx, local ? raw : arch_irq_raw(ctx));
        kernel_unlock();
    }
    proc_account_resume_current();

    proc_t* cproc = get_current_proc();
    /* Returning to user code: park point for a rendezvous opened while
     * this core was inside the kernel, and a quiescent-state report. */
    rcu_expedite_gate(cid);
    if(cproc != NULL && !cproc->is_core_idle_proc)
        rcu_qs_report();
    if(cproc != NULL && cproc->is_core_idle_proc) {
#ifdef KERNEL_SMP
        __sync_synchronize();
        if(_cpu_cores[cid].need_resched != 0)
            return;
#endif
        rcu_qs_report();
        rcu_expedite_gate(cid);
        arch_irq_idle();
    }
}

static int32_t copy_on_write(proc_t* proc, ewokos_addr_t v_addr) {
    if(proc == NULL || proc->space == NULL || proc->space->vm == NULL)
        return -1;
    v_addr = ALIGN_DOWN(v_addr, PAGE_SIZE);
    ewokos_addr_t phy_addr = resolve_phy_address(proc->space->vm, v_addr);

    /*
     * The page is there and this space holds its only reference: there is
     * nobody to copy it away from, it only has to become writable. That is
     * also what is found when another thread of the same proc took the same
     * fault first and has already backed or un-shared the page - threads
     * faulting together are served one after the other under the kernel
     * lock. Copying again would free the very page the first thread is
     * storing into at this moment: its stores are lost, and they land in a
     * page that is back in the allocator.
     */
    if(phy_addr != 0) {
        uint32_t ri = page_ref_index(phy_addr);
        if(ri < _pages_ref.max && _pages_ref.refs[ri] == 1) {
            if(map_page(proc->space->vm, v_addr, phy_addr,
                    AP_RW_RW, PTE_ATTR_WRBACK) != 0)
                return -1;
            if(v_addr >= USER_STACK_BOTTOM && v_addr < USER_STACK_TOP)
                arch_mark_stack_pte_noexec(proc->space->vm, v_addr);
            flush_tlb();
            return 0;
        }
    }

    char *page = kalloc_page();
    if(page == NULL) {
        return -1;
    }

    if(phy_addr != 0) {
        memcpy(page, (char*)P2V(phy_addr), PAGE_SIZE);
        unmap_page_ref(proc->space->vm, v_addr);
    }
    else {
        // Lazily reserved heap/stack pages have no backing page yet.
        memset(page, 0, PAGE_SIZE);
    }
    if(map_page_ref(proc->space->vm,
                v_addr,
                V2P(page),
                AP_RW_RW, PTE_ATTR_WRBACK) != 0) {
        unmap_page_ref_commit();
        kfree_page(page);
        return -1;
    }
    if(v_addr >= USER_STACK_BOTTOM && v_addr < USER_STACK_TOP)
        arch_mark_stack_pte_noexec(proc->space->vm, v_addr);
    unmap_page_ref_commit();
    flush_tlb();
    return 0;
}

/* Same backing step for the syscall-boundary checks (user_read_ok /
 * user_write_ok in proc.c), which run it before the kernel touches a user
 * buffer so an allocation failure fails the syscall instead of faulting. */
int32_t proc_fault_in_page(proc_t* proc, ewokos_addr_t v_addr) {
    return copy_on_write(proc, v_addr);
}

static inline uint8_t is_user_heap_or_stack_fault(proc_t* proc, ewokos_addr_t addr_fault) {
    if(proc == NULL || proc->space == NULL)
        return 0;

    ewokos_addr_t legel_addr_base = proc->space->rw_heap_base;
    uint8_t in_heap = (addr_fault >= legel_addr_base &&
                       addr_fault < proc->space->heap_size);
    uint8_t in_user_stack = (addr_fault >= USER_STACK_BOTTOM && addr_fault < USER_STACK_TOP);
    return (uint8_t)(in_heap || in_user_stack);
}

static inline uint8_t is_recoverable_user_data_fault(uint32_t status) {
    return arch_fault_recoverable(status);
}

/*
 * Snapshot a user proc exception and hand it to the core proc through the
 * kevent queue (KEV_PROC_CORE_DUMP) before the proc is torn down, so the crash
 * pid/pc/sp/fault address survive proc_exit. Only called for user procs; a
 * kernel-mode fault (cproc == NULL) halts instead and never reaches here.
 */
static void push_proc_core_dump(proc_t* cproc, context_t* ctx, uint32_t reason,
        uint32_t status, ewokos_addr_t fault_addr) {
    kev_core_dump_t dump;
    dump.pid = cproc->info.pid;
    dump.core = cproc->info.core;
    dump.reason = reason;
    dump.status = status;
    dump.fault_addr = fault_addr;
    dump.pc = (ewokos_addr_t)ctx->pc;
    dump.sp = (ewokos_addr_t)ctx->sp;

    /* snapshot the proc command so the crash log can name the dead proc */
    sstrncpy(dump.cmd, cproc->info.cmd, PROC_INFO_MAX_CMD_LEN - 1);
    dump.cmd[PROC_INFO_MAX_CMD_LEN - 1] = 0;

    /* snapshot the full register file, mirroring dump_ctx()'s arch layout */
    arch_fill_core_dump_regs(&dump, ctx);

    kev_push_core_dump(&dump);
}

/*
 * Per-core guard against a cascading fault.
 *
 * The abort handlers walk the dying proc's OWN memory before tearing it down:
 * dump_ctx(&cproc->ctx), dump_user_stack_words(), push_proc_core_dump() and
 * then proc_exit -> proc_terminate. If that proc is already corrupt (smashed
 * page tables, a bogus space, an inconsistent saved ctx - exactly the state
 * that produced the fault in the first place), one of those accesses faults
 * AGAIN.
 *
 * __irq_disable() masks IRQ/FIQ but NOT data/prefetch/undef aborts, and on ARM
 * a nested abort re-enters on the same banked abort stack, overwriting the
 * saved frame. Without a guard this recurses until the kernel stack overflows
 * - a chain crash triggered by the very handler meant to contain the fault.
 * Detecting re-entry on the same core and halting turns that unbounded cascade
 * into a single, diagnosable stop.
 */
static uint8_t _abort_in_progress[CPU_MAX_CORES];

uint32_t abort_guard_enter(const char* what) {
    uint32_t core = get_core_id();
    if(core >= CPU_MAX_CORES)
        core = 0;
    if(_abort_in_progress[core]) {
        printf("kernel: nested %s abort on core %d, halting to stop cascade\n", what, core);
        halt();
    }
    _abort_in_progress[core] = 1;
    return core;
}

void abort_guard_leave(uint32_t core) {
    if(core < CPU_MAX_CORES)
        _abort_in_progress[core] = 0;
}

/*
 * Was this fault taken while the CPU was running KERNEL code?
 *
 * abort_from_kernel() is arch specific (it reads the pre-exception program
 * status saved in the context) and now lives in each platform's
 * kernel/platform/<arch>/arch/common/src/irq.c; it is declared extern in
 * <kernel/irq.h>.
 */

/*
 * A fault taken in USER mode is handled under the kernel lock, exactly like a
 * syscall or an irq. Ending the faulting proc walks the task table, the ipc
 * and semaphore queues, the kevent queue and the scheduler, and the dump goes
 * through the kernel printf with its single static buffer. Several threads of
 * one proc can fault on different cores at the same moment (a thread started
 * on a bad entry is enough); doing all of that unserialized against each other
 * and against the cores that ARE inside the kernel corrupts those structures.
 *
 * The current task is looked up again once the lock is held. It may have been
 * ended from another core (its proc faulted or was killed there) while it was
 * still in user mode here, and trapped before the kick arrived: NULL then
 * means "nothing left to end", NOT a kernel fault. Halting on it stopped the
 * core for good, together with every task bound to that core.
 *
 * User mode never holds the lock; the check only keeps a broken caller from
 * deadlocking on itself.
 */
proc_t* abort_user_enter(uint32_t* locked) {
    *locked = 0;
    if(kernel_lock_check() == 0) {
        kernel_lock();
        *locked = 1;
    }
    return get_current_proc();
}

/* the fault was resolved: back to the task */
void abort_user_leave(uint32_t locked) {
    if(locked != 0)
        kernel_unlock();
}

/* End the proc of the faulting task - or, with cproc NULL, just leave the
 * already ended context - and switch to the next task. */
void abort_user_kill(context_t* ctx, proc_t* cproc, uint32_t locked) {
    proc_exit(ctx, cproc != NULL ? proc_get_proc(cproc) : NULL, -1);
    if(locked != 0)
        kernel_unlock();
}

void undef_abort_handler(context_t* ctx, uint32_t status) {
    (void)ctx;
    (void)status;
    __irq_disable();
    uint32_t core = abort_guard_enter("undef");
    uint32_t locked = 0;

    if(abort_from_kernel(ctx)) {
        printf("_kernel, undef instruction abort in KERNEL mode!! (core %d) - kernel bug\n", core);
        dump_ctx(ctx);
        halt();
    }

    proc_t* cproc = abort_user_enter(&locked);
    if(cproc == NULL) {
        abort_user_kill(ctx, NULL, locked);
        abort_guard_leave(core);
        return;
    }

    printf("pid: %d(%s), undef instrunction abort!! (core %d)\n", cproc->info.pid, cproc->info.cmd, core);
    dump_ctx(&cproc->ctx);

    push_proc_core_dump(cproc, ctx, KEV_CORE_DUMP_UNDEF, status, (ewokos_addr_t)ctx->pc);
    abort_user_kill(ctx, cproc, locked);
    abort_guard_leave(core);
}

void prefetch_abort_handler(context_t* ctx, uint32_t status) {
    (void)ctx;
    __irq_disable();
    uint32_t core = abort_guard_enter("prefetch");
    uint32_t locked = 0;

    if(abort_from_kernel(ctx)) {
        printf("_kernel, prefetch abort in KERNEL mode!! (core %d) code:0x%x - kernel bug\n", core, status);
#ifdef __riscv
        /* ra and sbadaddr exist only in the RISC-V context_t */
        proc_t* kp = get_current_proc();
        printf("PC: %016lx RA: %016lx BADADDR: %016lx proc:%d(%s)\n",
               (unsigned long)ctx->pc, (unsigned long)ctx->ra,
               (unsigned long)ctx->sbadaddr,
               kp ? kp->info.pid : -1, kp ? kp->info.cmd : "?");
#endif
        dump_ctx(ctx);
        halt();
    }

    proc_t* cproc = abort_user_enter(&locked);
    if(cproc == NULL) {
        abort_user_kill(ctx, NULL, locked);
        abort_guard_leave(core);
        return;
    }
    /*kprintf("handle prefetch abort: %d, status: 0x%x, addr: 0x%x\n", cproc->info.pid, status, ctx->pc);

    if(((status & 0x1D) == 0xD || //permissions fault only
        (status & 0x1F) == 0x6) && 
            ctx->pc < cproc->space->heap_size) { //in proc heap only
        if (kernel_lock_check() > 0)
            return;

        kernel_lock();
        int32_t res = copy_on_write(cproc, ctx->pc);
        kernel_unlock();
        if(res == 0)
            return;
    }
    */

    printf("pid: %d(%s), prefetch abort!! (core %d) code:0x%x\n", cproc->info.pid, cproc->info.cmd, core, status);
    arch_dump_prefetch_extra(ctx);
    dump_ctx(&cproc->ctx);
    arch_dump_user_fault(cproc, ctx);

    push_proc_core_dump(cproc, ctx, KEV_CORE_DUMP_PREFETCH, status, (ewokos_addr_t)ctx->pc);
    abort_user_kill(ctx, cproc, locked);
    abort_guard_leave(core);
}

void data_abort_handler(context_t* ctx, ewokos_addr_t addr_fault, uint32_t status) {
    (void)ctx;
    __irq_disable();
    uint32_t core = abort_guard_enter("data");
    uint32_t locked = 0;
    proc_t* cproc = NULL;
    if(abort_from_kernel(ctx)) {
        cproc = get_current_proc();
        if(cproc == NULL) {
            printf("_kernel, data abort!! core: %d, at: 0x%llX status: 0x%X\n", 
                get_core_id(), (unsigned long long)addr_fault, status);
            dump_ctx(ctx);
            halt();
        }
        /* Kernel-mode access to the CURRENT proc's user heap/stack is legal:
         * syscalls copy results straight into user buffers (e.g. memcpy in
         * sys_get_sys_info). SYS_MALLOC_RELEASE leaves unmapped holes in that
         * heap which refault zeroed on reuse, so such a write can take a
         * same-EL translation fault here. Back the page exactly like the
         * user-mode demand path and retry the instruction; anything else
         * (kernel VA, foreign address, permission bug) stays a fatal kernel
         * bug. */
        if(is_recoverable_user_data_fault(status) &&
                is_user_heap_or_stack_fault(cproc, addr_fault)) {
            int32_t res;
            if(kernel_lock_check() > 0) {
                /* Already serialized on this core (syscall path holds the
                 * kernel lock); taking it again would deadlock. */
                res = copy_on_write(cproc, addr_fault);
            }
            else {
                kernel_lock();
                res = copy_on_write(cproc, addr_fault);
                kernel_unlock();
            }
            if(res == 0) {
                abort_guard_leave(core);
                return;
            }
            /*
             * Backing failed: the page allocator or page-table memory is
             * exhausted. This is OOM, not a kernel bug - the syscall writing
             * into the user buffer cannot complete, but halting would take
             * the whole system down for one task's memory shortage. End the
             * faulting task exactly like a user-mode OOM fault and schedule
             * away. The interrupted syscall flow never resumes, so when this
             * core owns the kernel lock it must be released here (locked=1
             * makes abort_user_kill do it); otherwise take it first so the
             * teardown runs serialized like every other exit path.
             */
            if(kernel_lock_check() == 0)
                kernel_lock();
            printf("pid: %d(%s), core: %d, kernel write to user page 0x%llX failed: out of memory, task ended\n",
                cproc->info.pid, cproc->info.cmd, core,
                (unsigned long long)addr_fault);
            push_proc_core_dump(cproc, ctx, KEV_CORE_DUMP_DATA, status, addr_fault);
            abort_user_kill(ctx, cproc, 1);
            abort_guard_leave(core);
            return;
        }
        printf("_kernel, data abort in KERNEL mode!! (core %d) at: 0x%llX status: 0x%X - kernel bug\n",
            core, (unsigned long long)addr_fault, status);
        dump_ctx(ctx);
        kout_abort_release();
        halt();
    }
    //kprintf("handle data abort: %d, 0x%x, 0x%x\n", cproc->info.pid, status, addr_fault);

    cproc = abort_user_enter(&locked);
    if(cproc == NULL) {
        abort_user_kill(ctx, NULL, locked);
        abort_guard_leave(core);
        return;
    }

    uint32_t err = 0;
    const char* errmsg = "";
    ewokos_addr_t legel_addr_base = (cproc->space != NULL) ? cproc->space->rw_heap_base : 0;
    ewokos_addr_t legel_heap_size = (cproc->space != NULL) ? cproc->space->heap_size : 0;
    uint8_t recoverable = is_recoverable_user_data_fault(status);
    uint8_t in_user_heap_or_stack = is_user_heap_or_stack_fault(cproc, addr_fault);
    ewokos_addr_t fault_page_phy = 0;
    if(cproc->space != NULL && cproc->space->vm != NULL) {
        fault_page_phy = resolve_phy_address(cproc->space->vm, ALIGN_DOWN(addr_fault, PAGE_SIZE));
    }

    if(recoverable) {
        if(in_user_heap_or_stack) {
            if(copy_on_write(cproc, addr_fault) == 0) {
                abort_user_leave(locked);
                abort_guard_leave(core);
                return;
            }
            err = 1;
            errmsg = "copy on write failed";
        }
        else {
            err = 2;
            errmsg = "illegel address";
        }
    }
    else {
        err = 3;
        errmsg = "access denied";
    }

    printf("\npid: %d(%s), core: %d, EPC: 0x%llX RA: 0x%llX, data abort at: 0x%llX, status: 0x%X\n",
            cproc->info.pid, cproc->info.cmd, cproc->info.core,
            (unsigned long long)ctx->pc,
#ifdef __riscv
            (unsigned long long)ctx->ra,
#else
            (unsigned long long)ctx->lr,
#endif
            (unsigned long long)addr_fault, status);
    printf("\tdebug: recov=%d in_heap_or_stack=%d heap(0x%llX->0x%llX) page_phy=0x%llX\n",
            recoverable,
            in_user_heap_or_stack,
            (unsigned long long)legel_addr_base,
            (unsigned long long)legel_heap_size,
            (unsigned long long)fault_page_phy);
    if(err == 2) //illegel address
        printf("\terror: %s! heap(0x%llX->0x%llX)\n",
                errmsg,
                (unsigned long long)legel_addr_base,
                (unsigned long long)legel_heap_size);
    else
        printf("\terror: %s!\n", errmsg);

    dump_ctx(ctx);
    arch_dump_user_fault(cproc, ctx);
    push_proc_core_dump(cproc, ctx, KEV_CORE_DUMP_DATA, status, addr_fault);
    abort_user_kill(ctx, cproc, locked);
    abort_guard_leave(core);
}

void irq_init(void) {
    irq_init_arch();
    interrupt_init();
    /*
     * Boot core only. CNTKCTL_EL1/scounteren are per-core, so each AP repeats
     * this in _slave_kernel_entry_c() before it can host a user task.
     */
    arch_enable_user_cnt();
    _kernel_info.uptime_sec = 0;
    _kernel_info.uptime_usec = 0;
    _irq_tic_second = 0;
    _irq_tic_last_usec = timer_read_sys_usec();
    irq_enable_arch(IRQ_TIMER0);

#ifdef KERNEL_SMP
    ipi_enable_all();
#endif
}
