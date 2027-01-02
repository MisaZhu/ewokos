#include <mm/mmu.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/kmalloc_vm.h>
#include <mm/shm.h>
#include <mm/dma.h>
#include <kstring.h>
#include <kernel/core.h>
#include <kernel/kernel.h>
#include <kernel/system.h>
#include <kernel/hw_info.h>
#include <kernel/proc.h>
#include <kernel/irq.h>
#include <kernel/schedule.h>
#include <kernel/kevqueue.h>
#include <dev/timer.h>
#include <kprintf.h>
#include <dev/uart.h>
#include <dev/sd.h>
#include <stddef.h>
#include <sysinfo.h>
#include <kernel/semaphore.h>
#include <kernel/trace.h>




kernel_info_t _kernel_info;

/*
 * ARM32 keeps a fixed high-vector alias at INTERRUPT_VECTOR_BASE. AArch64 uses
 * VBAR_EL1 directly and points it at _sys_info.vector_base inside the mapped
 * kernel image, so no extra low alias is needed there.
 */
static void __attribute__((optimize("O0"))) copy_interrupt_table(void) {
    uint32_t *vsrc = &interrupt_table_start;
    //uint32_t *vdst = (uint32_t*)INTERRUPT_VECTOR_BASE;
    uint32_t *vdst = (uint32_t*)(_sys_info.vector_base);
    if(vsrc == vdst)
        return;
    while(vsrc < &interrupt_table_end) {
        *vdst++ = *vsrc++;
    }
}

static void set_kernel_vm(page_dir_entry_t* vm) {
    memset(vm, 0, PAGE_DIR_SIZE);
    flush_dcache();

#ifdef INTERRUPT_VECTOR_BASE
    //map interrupt vector to high(virtual) mem
    map_pages_size(vm, INTERRUPT_VECTOR_BASE, _sys_info.vector_base, PAGE_SIZE, AP_RW_D, PTE_ATTR_WRBACK);
#endif
    //map kernel image
    map_pages(vm, KERNEL_BASE, _sys_info.phy_offset, V2P(KERNEL_IMAGE_END), AP_RW_D, PTE_ATTR_WRBACK_ALLOCATE);
    //map kernel page dir
    map_pages(vm, KERNEL_PAGE_DIR_BASE, V2P(KERNEL_PAGE_DIR_BASE), V2P(KERNEL_PAGE_DIR_END), AP_RW_D, PTE_ATTR_WRBACK);

    //map kernel sys_state memory
    map_pages(vm, KERNEL_VSYSCALL_INFO_BASE, V2P(KERNEL_VSYSCALL_INFO_BASE), V2P(KERNEL_VSYSCALL_INFO_END), AP_RW_RW, PTE_ATTR_DEV);
    _kernel_info.vsyscall_info = (vsyscall_info_t*) KERNEL_VSYSCALL_INFO_BASE;

    //map kmalloc bootstrap carve-out (identity-mapped reserve; the main
    //kmalloc window above the direct map is page-backed on demand)
    map_pages(vm, KMALLOC_BOOT_BASE, V2P(KMALLOC_BOOT_BASE), V2P(KMALLOC_BOOT_END), AP_RW_D, PTE_ATTR_WRBACK);
    //map allocatable memory page dir
    map_pages(vm, ALLOCABLE_PAGE_DIR_BASE, V2P(ALLOCABLE_PAGE_DIR_BASE), V2P(ALLOCABLE_PAGE_DIR_END), AP_RW_D, PTE_ATTR_WRBACK);
    //map MMIO to high(virtual) mem.
    map_pages_size(vm, _sys_info.mmio.v_base, _sys_info.mmio.phy_base, _sys_info.mmio.size, AP_RW_D, PTE_ATTR_DEV);
    arch_vm(vm);
}

static void reset_kernel_vm(void) {
    page_dir_entry_t* vm = (page_dir_entry_t*)KERNEL_PAGE_DIR_BASE;
    //map kmalloc bootstrap carve-out (identity-mapped reserve)
    map_pages(vm, KMALLOC_BOOT_BASE, V2P(KMALLOC_BOOT_BASE), V2P(KMALLOC_BOOT_END), AP_RW_D, PTE_ATTR_WRBACK);
    //map allocatable memory page dir
    map_pages(vm, ALLOCABLE_PAGE_DIR_BASE, V2P(ALLOCABLE_PAGE_DIR_BASE), V2P(ALLOCABLE_PAGE_DIR_END), AP_RW_D, PTE_ATTR_WRBACK);
    //map MMIO to high(virtual) mem.
    flush_tlb();
}


/*
 * Direct-map the allocable physical span. Weak default: the span is one
 * contiguous DRAM run, so a single linear map covers it. BSPs with
 * discontiguous DRAM (8gen3: two banks separated by a 16GB physical hole)
 * override this to map only the real DRAM runs - mapping the hole as
 * cacheable would let CPU speculation touch non-existent DRAM (SError).
 */
__attribute__((weak)) int32_t arch_map_allocable_pages(page_dir_entry_t* vm) {
    ewokos_addr_t cur = _sys_info.allocable_phy_mem_base;
    ewokos_addr_t top = _sys_info.allocable_phy_mem_top;
    if(cur < top && map_pages(vm, P2V(cur), cur, top,
            AP_RW_D, PTE_ATTR_WRBACK) != 0)
        return -1;
    return 0;
}

static int32_t map_allocable_pages(page_dir_entry_t* vm) {
    /* sys_dma is a DMA-reachable range constraint over general RAM, not a
     * reserved carve-out: its pages are direct-mapped WRBACK like all
     * allocable RAM and flipped to a non-cacheable attribute per-page only
     * while a DMA allocation / shm segment owns them (see dma.c and
     * mm/shm.c). The identity DMA window is mapped on demand by
     * sys_dma_alloc(), so no whole-range mapping is needed here. */
    if(arch_map_allocable_pages(vm) != 0)
        return -1;
    flush_tlb();
    return 0;
}

/*
 * Install the kernel view into a fresh per-process address space. The page
 * table layout is arch specific, so the actual clone is an arch hook (declared
 * in <kernel/kernel.h>): this weak default rebuilds the full kernel mapping
 * plus the allocable direct map (used by riscv and any arch without a shared
 * high-half), while x86/aarch64/arm override it in
 * kernel/platform/<arch>/arch/common/src/kernel_arch.c to share the kernel
 * high-half tables and keep only the user half private.
 */
__attribute__((weak)) void arch_set_proc_vm(page_dir_entry_t* vm) {
    set_kernel_vm(vm);
    (void)map_allocable_pages(vm);
    /* arches with a private kernel half (riscv) also need the currently
       backed kmalloc window; arch_sync_kmalloc keeps it current afterwards */
    for(ewokos_addr_t va = KMALLOC_BASE; va < kmalloc_backed_end(); va += PAGE_SIZE) {
        ewokos_addr_t phy = resolve_phy_address(_kernel_info.kernel_vm, va);
        map_page(vm, va, phy, AP_RW_D, PTE_ATTR_WRBACK);
    }
}

/*
 * Publish kmalloc main-window growth/shrink to every live process address
 * space. Weak default maps/unmaps each page in every private kernel half
 * (riscv rebuilds its kernel tables per process and traps run on the process
 * VM). Arches that share kernel table entries by value at fork (aarch64/arm)
 * override this to copy the newly created root/L1 entries; x86 shares the
 * covering PDPT entry's PD by reference and overrides with a no-op.
 * Called under the kernel lock with pages quiescent (same contract as
 * page_move). Threads share their owner's space: TASK_TYPE_PROC only.
 */
__attribute__((weak)) void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped) {
    for(int32_t pid = 0; pid < (int32_t)_kernel_config.max_task_num; pid++) {
        proc_t* p = proc_get(pid);
        if(p == NULL || p->info.type != TASK_TYPE_PROC ||
                p->space == NULL || p->space->vm == NULL ||
                p->space->vm == _kernel_info.kernel_vm)
            continue;
        for(uint32_t i = 0; i < pages; i++) {
            ewokos_addr_t va = vaddr + i*PAGE_SIZE;
            if(mapped) {
                ewokos_addr_t phy = resolve_phy_address(_kernel_info.kernel_vm, va);
                map_page(p->space->vm, va, phy, AP_RW_D, PTE_ATTR_WRBACK);
            }
            else {
                unmap_page(p->space->vm, va);
            }
        }
    }
    flush_tlb();
}

void set_vm(page_dir_entry_t* vm) {
    arch_set_proc_vm(vm);
}

static void init_kernel_vm(void) {
    _pages_ref.max = 0;
    _kernel_info.kernel_vm = (page_dir_entry_t*)KERNEL_PAGE_DIR_BASE;
    //get kalloc(4k memblocks) ready just for kernel page tables.
    kalloc_reset();
    kalloc_append(KERNEL_PAGE_DIR_BASE+PAGE_DIR_SIZE, KERNEL_PAGE_DIR_END); 

    //switch to two-levels 4k page_size type paging
    set_kernel_vm(_kernel_info.kernel_vm);
    //Use physical address of kernel virtual memory as the new virtual memory page dir table base.
    set_translation_table_base(V2P((ewokos_addr_t)_kernel_info.kernel_vm));
    /* The boot page table mapped the image Strongly-ordered, where LDREX/STREX
     * (mcore_lock) is undefined. The real page dir maps the kernel WB, so the
     * kalloc spinlocks (first used by set_kernel_vm's map_page->kalloc1k) are
     * only valid from here on. */
    kalloc_locks_enable();

    /* This reserved region is outside the image's BSS.  In particular, the
     * fine-clock seqlock must start even; stale odd RAM would make every
     * userspace clock read and precise sleep reject the published clock.
     * Initialise only at boot, not in set_kernel_vm(), which is also used
     * when creating per-process mappings on some architectures. */
    memset(_kernel_info.vsyscall_info, 0, sizeof(*_kernel_info.vsyscall_info));
}

static void init_allocable_mem(void) {
    //printf("kernel: kalloc init for allocable page dir\n");
    kalloc_append(ALLOCABLE_PAGE_DIR_BASE, ALLOCABLE_PAGE_DIR_END); 
    //printf("kernel: mapping allocable pages\n");
    if(map_allocable_pages(_kernel_info.kernel_vm) != 0) {
        kout_str("kernel: allocable page-table pool exhausted\n");
        halt();
    }
    /* The early appends (kernel/allocable page dirs) fed map_pages(); drain
       leftover pool pages so live page tables never sit in the general free
       list. kalloc_arch() below re-adds only real free DRAM. */
    kalloc_free_list_reset();
    
    //_pages_ref.max = kalloc_append(P2V(_sys_info.allocable_phy_mem_base), P2V(_sys_info.allocable_phy_mem_top));
    _pages_ref.max = (_sys_info.allocable_phy_mem_top - _sys_info.allocable_phy_mem_base) / PAGE_SIZE;
    _pages_ref.refs = kmalloc(_pages_ref.max * sizeof(page_ref_t));
    _pages_ref.phy_base = _sys_info.allocable_phy_mem_base;
    memset(_pages_ref.refs, 0, _pages_ref.max * sizeof(page_ref_t));
    /* occupancy bitmap mirroring the free list, for contiguous DMA allocation
     * and page_move compaction. Must exist BEFORE kalloc_arch(): it starts
     * all-busy and only kalloc_append() of real free pages clears bits, so
     * reserved pools / firmware holes never look like free contiguous runs. */
    kalloc_busy_init(_pages_ref.max);
    kalloc_arch();
    /* free list populated in place with the reserve partition: general
       frees switch from ascending boot append to LIFO prepend */
    kalloc_boot_append_done();
    /* page allocator fully up: kmalloc may now claim general-RAM pages
       for its dynamic main window (no reservation) */
    kmalloc_page_mode_enable();
}

__attribute__((weak)) void arch_early_log_dump(void) {
}
__attribute__((weak)) void arch_diag_stage(uint32_t stage) {
    (void)stage;
}

#ifdef KERNEL_SMP
/*
 * Resolve which logical core a secondary (AP) core binds to during bring-up.
 * Weak default keeps the detected core id; x86 overrides it in
 * kernel/platform/x86/arch/common/src/kernel_arch.c because its AP trampoline
 * passes the target logical core id explicitly.
 */
__attribute__((weak)) uint32_t arch_slave_resolve_core(uint32_t boot_core_id, uint32_t detected_cid) {
    (void)boot_core_id;
    return detected_cid;
}

__attribute__((weak)) void arch_smp_report(void) {
}
__attribute__((weak)) void arch_smp_ap_stage(uint32_t cid, uint32_t st) {
    (void)cid; (void)st;
}
__attribute__((weak)) uint32_t arch_smp_ap_stage_get(uint32_t cid) {
    (void)cid; return 0;
}

static void __attribute__((optimize("O0"), noreturn)) slave_kernel_continue(uint32_t cid) {
    arch_smp_ap_stage(cid, 4);
    cpu_core_ready(cid);
    arch_smp_ap_stage(cid, 5);
    /*
     * The counter-access enable is a per-core control register (CNTKCTL_EL1 on
     * arm/aarch64, scounteren on riscv), so a task migrated to this AP would
     * take an EL0 trap reading the clock libc interpolates from. irq_init()
     * only covers the boot core.
     */
    arch_enable_user_cnt();
    arch_enable_user_cache_maint();
    flush_dcache();
    proc_t* idle_proc = _cpu_cores[cid].idle_proc;

    /*
     * Keep each AP attached to its idle task even before the first real task is
     * dispatched. The global run_usec accounting uses the idle task to infer per
     * core idle time, and the scheduler also expects an idle current task when
     * an AP wakes on IPI. This MUST happen before the local tick is armed: an
     * early FIQ with no current proc lets schedule() switch from NULL to the
     * idle proc, restoring its inherited (never-run) context on this core.
     */
    if(idle_proc != NULL) {
        idle_proc->info.state = RUNNING;
        idle_proc->info.wait_for = 0;
        set_current_proc(idle_proc);
        proc_account_resume_current();
    }

    /*
     * Arm this AP's own per-core virtual timer (CNTV) and unmask its PPI in
     * the GIC. Without a local tick a CPU-bound task on this core is never
     * preempted and starves every other task pinned here (sshd / X included),
     * freezing the box while one core spins. The boot-core tick alone cannot
     * guarantee timely preemption on remote cores.
     */
    timer_set_interval(0, _kernel_config.timer_freq);
    irq_enable_core_arch(cid, IRQ_TIMER0);
    __irq_enable();
    arch_smp_ap_stage(cid, 6);
    _cpu_cores[cid].actived = true;
    arch_smp_ap_stage(cid, 7);
    halt();
}

void __attribute__((optimize("O0"))) _slave_kernel_entry_c(uint32_t boot_core_id) {
    /*
     * Bind this AP to its logical core (arch hook), then switch to the full
     * kernel VM before cpu_core_ready() touches LAPIC/GIC/MMIO state - the AP
     * trampoline runs on bootstrap tables that map only early kernel memory.
     */
    arch_smp_ap_stage(boot_core_id, 1);
    uint32_t cid = arch_slave_resolve_core(boot_core_id, get_core_id());
    arch_smp_ap_stage(cid, 2);
    set_translation_table_base(V2P((ewokos_addr_t)_kernel_info.kernel_vm));
    arch_smp_ap_stage(cid, 3);
    /*
     * The bootstrap tables do not map the runtime per-core SVC stacks, so
     * every AP enters on the shared static _ap_boot_stack (bring-up is
     * serialized by the actived wait in the boot loop).  Now that the full
     * kernel VM is active, hand off to this core's kmalloc'd stack BEFORE
     * actived is published, so the next AP can reuse _ap_boot_stack safely.
     * All four SMP arches (aarch64/x86/riscv/arm v7) provide a strong asm
     * override; the weak default below is the fallback for platforms
     * without one.
     */
    arch_ap_stack_handoff(cid, slave_kernel_continue);
}

void __attribute__((weak, noreturn)) arch_ap_stack_handoff(uint32_t cid, void (*cont)(uint32_t)) {
    cont(cid);
    __builtin_unreachable();
}
#endif

static void logo(void) {
    printf(
            "-----------------------------------------------------\n"
            " ______           ______  _    _   ______  ______ \n"
            "(  ___ \\|\\     /|(  __  )| \\  / \\ (  __  )(  ___ \\\n"
            "| (__   | | _ | || |  | || (_/  / | |  | || (____\n"
            "|  __)  | |( )| || |  | ||  _  (  | |  | |(____  )\n"
            "| (___  | || || || |__| || ( \\  \\ | |__| |  ___) |\n"
            "(______/(_______)(______)|_/  \\_/ (______)\\______)\n");
}

/*
 * Boot banner + memory-layout dump. Address widths are arch specific, so the
 * whole thing is an arch hook (declared in <kernel/kernel.h>). This weak
 * default prints 32-bit addresses and is used by arm/riscv/x86; aarch64
 * overrides it in kernel/platform/aarch64/arch/common/src/kernel_arch.c to
 * print full 64-bit addresses split into hi/lo words.
 */
__attribute__((weak)) void arch_show_config(void) {
    printf("\n"
          "  machine              %s\n" 
          "  arch                 %s-%dk\n"
          "  cores                %d\n"
          "  kernel_timer_freq    %d\n"
          "  mem_offset           0x%08x\n"
          "  phy mem size         %d MB\n"
          "  usable mem size      %d MB\n"
          "  mmio_base            Phy:0x%08x V:0x%08x (%d MB)\n"
          "  kernel image         Phy:0x%08x ~ 0x%08x (%d KB)\n"
          "  vsyscall info        Phy:0x%08x ~ 0x%08x (%d KB)\n"
          "  kernel page dir      Phy:0x%08x ~ 0x%08x (%d KB)\n"
          "  allocable page dir   Phy:0x%08x ~ 0x%08x (%d MB)\n"
          "  kmalloc boot         Phy:0x%08x ~ 0x%08x (%d MB)\n"
          "  kmalloc window       V:0x%08x ~ 0x%08x (%d MB max)\n"
          "  sys_dma_base         Phy:0x%08x ~ 0x%08x (%d MB)\n"
          "  allocable mem info   Phy:0x%08x ~ 0x%08x (%d MB)\n"
          "  max task total       %d\n"
          "-----------------------------------------------------\n",
            _sys_info.machine,
            _sys_info.arch, PAGE_SIZE/1024,
            _kernel_config.cores,
            _kernel_config.timer_freq,
            _sys_info.phy_offset,
            _sys_info.total_phy_mem_size/(1*MB),
            _sys_info.total_usable_mem_size / (1*MB),
            _sys_info.mmio.phy_base, _sys_info.mmio.v_base, _sys_info.mmio.size/(1*MB),
            V2P(_kernel_start), V2P(_kernel_end), (_kernel_end - _kernel_start) / (1*KB),
            V2P(KERNEL_VSYSCALL_INFO_BASE), V2P(KERNEL_VSYSCALL_INFO_END), KERNEL_VSYSCALL_INFO_SIZE / (1*KB),
            V2P(KERNEL_PAGE_DIR_BASE), V2P(KERNEL_PAGE_DIR_END), KERNEL_PAGE_DIR_SIZE / (1*KB),
            V2P(ALLOCABLE_PAGE_DIR_BASE), V2P(ALLOCABLE_PAGE_DIR_END), ALLOCABLE_PAGE_DIR_SIZE / (1*MB),
            V2P(KMALLOC_BOOT_BASE), V2P(KMALLOC_BOOT_END), KMALLOC_BOOT_SIZE / (1*MB),
            KMALLOC_BASE, KMALLOC_END, (KMALLOC_END - KMALLOC_BASE) / (1*MB),
            _sys_info.sys_dma.phy_base, _sys_info.sys_dma.phy_base+_sys_info.sys_dma.size, _sys_info.sys_dma.size/(1*MB),
            _sys_info.allocable_phy_mem_base, _sys_info.allocable_phy_mem_top, (uint32_t)(get_free_mem_size() / (1*MB)),
            _kernel_config.max_task_num);
}

int32_t load_init_proc(void);

/*
 * Very early per-arch entry fixup, run before the bss clear. Weak no-op
 * default; x86 overrides it in
 * kernel/platform/x86/arch/common/src/kernel_arch.c to mask interrupts.
 */
__attribute__((weak)) void arch_kernel_entry_early(void) {
}

void _kernel_entry_c(void) {
    arch_kernel_entry_early();
    //clear bss
#if defined(PAGE_SIZE_16K) || defined(PAGE_SIZE_64K)
    for(volatile char* p = _bss_start; p < (volatile char*)_bss_end; p++)
        *p = 0;
#else
    memset(_bss_start, 0, (size_t)(_bss_end - _bss_start));
#endif
    sys_info_init();

    copy_interrupt_table();

    init_kernel_vm();  

    arch_enable_user_cache_maint();
    uart_dev_init(19200);
    kout_str("\n=== ewokos booting ===\n\n");
    kout_str("kernel: init kernel malloc     ... ");
    kmalloc_init(); //init kmalloc with min size for just early stage kernel load
    kout_str("[OK]\n");

    kout_str("kernel: init sd                ... ");
    if(sd_init() != 0)
        kout_str("[FAILED]\n");
    else
        kout_str("[OK]\n");
    kout_str("kernel: load kernel config     ... ");
    load_kernel_config();
    sys_info_config();
    kout_str("[OK]\n");

    /* Register the shm/dma reserve ranges BEFORE init_allocable_mem()
     * populates the page free list: boot appends then route pages into the
     * [general | shm | dma] partition in place. Re-partitioning a fully
     * populated list afterwards means a full-list walk per registration -
     * seconds of boot delay on large-RAM machines under virtualization.
     * Both only need sys_info_config()'s final layout and kernel.conf. */
    dma_init();
    shm_init();

    /* Back proc_info[] for exactly max_task_num entries: zero the configured
       slots and unmap the tail of the ceiling-sized VA window, so a pid past
       the runtime bound faults instead of reading reserved garbage. */
    {
        uint32_t used = ALIGN_UP(sizeof(vsyscall_info_t) +
                _kernel_config.max_task_num*sizeof(proc_base_info_t), PAGE_SIZE);
        memset(_kernel_info.vsyscall_info->proc_info, 0,
                _kernel_config.max_task_num*sizeof(proc_base_info_t));
        if(used < KERNEL_VSYSCALL_INFO_SIZE) {
            unmap_pages(_kernel_info.kernel_vm, KERNEL_VSYSCALL_INFO_BASE + used,
                    (KERNEL_VSYSCALL_INFO_SIZE - used)/PAGE_SIZE);
            flush_tlb();
        }
    }

    uart_dev_init(_kernel_config.uart_baud);

    kout_str("kernel: remapping kernel mem   ... ");
    reset_kernel_vm();
    kmalloc_init(); //init kmalloc again with config info;
    kmalloc_vm_init(); //init kmalloc extra;
    kout_str("[OK]\n");

    //printf("kernel: init allocable memory  ... ");
    init_allocable_mem(); //init the rest allocable memory VM
    //printf("[ok] (%d MB)\n", (get_free_mem_size() / (1*MB)));

    logo();
    arch_show_config();
    arch_early_log_dump();

    kout_str("kernel: init kernel event      ... ");
    if(kev_init() != 0) {
        kout_str("[FAILED]\n");
        halt();
    }
    kout_str("[OK]\n");

    //printf("kernel: init semaphore         ... ");
    semaphore_init();
    //printf("[ok]\n");

    //printf("kernel: init irq               ... ");
    irq_init();

    /* grace-period machinery for deferred reclamation; must precede any
     * proc creation so call_rcu() never runs against an uninitialized core */
    rcu_init();

    /* Dedicated page-table pool: carve general-RAM pages (the free-list head,
     * outside the shm/dma reserves just registered) so unmovable page-table
     * pages never litter the contiguity-critical ranges under memory pressure.
     * ARM32 tables are 1K chunks (kalloc1k), not whole pages - no pool there. */
#ifndef __arm__
    kalloc_pt_pool_init();
#endif

    /* Kernel trace ring: a fixed page-backed buffer used by the scheduler
     * hooks and the user marker syscall.  Allocation failure only disables
     * tracing (the boot continues). */
    trace_init();

    //printf("kernel: init processes table   ... ");
    if(procs_init() != 0)
        halt();

    printf("kernel: loading init ... ");
    if(load_init_proc() != 0)  {
        printf("[failed!]\n");
        halt();
    }
    printf("[ok]\n");

#ifdef __x86_64__
	extern void console_handoff(void);
    console_handoff();
#endif

    kfork_core_halt(0);
    if(_cpu_cores[0].idle_proc != NULL) {
        _cpu_cores[0].idle_proc->info.state = RUNNING;
        _cpu_cores[0].idle_proc->info.wait_for = 0;
        set_current_proc(_cpu_cores[0].idle_proc);
        proc_account_resume_current();
    }
#ifdef KERNEL_SMP
    _cpu_cores[0].actived = true;
    kernel_lock_init();
    /* Cache the count: _sys_info.cores lives in writable kernel memory and a
     * stray write must not make the bring-up loop run past the real cores. */
    uint32_t ncores = _sys_info.cores;
    if(ncores > CPU_MAX_CORES)
        ncores = CPU_MAX_CORES;
    /*
     * Per-core SVC stacks sized by the ACTUAL core count, not by the linker
     * image: APs enter on the shared static _ap_boot_stack and switch to
     * these after the kernel VM is active (arch_ap_stack_handoff).  Core 0
     * keeps the static _svc_stack.  kmalloc is 16-byte aligned (trunk), so
     * the stack tops satisfy the SP alignment rules.
     */
    for(uint32_t i=1; i<ncores; i++) {
        char* stk = kmalloc(CORE_SVC_STACK_SIZE);
        if(stk == NULL) {
            printf("kernel: no memory for core %d svc stack\n", i);
            halt();
        }
        _core_svc_stacks[i] = (ewokos_addr_t)(stk + CORE_SVC_STACK_SIZE);
    }
    printf("kernel: start cores ... 0");
    for(uint32_t i=1; i<ncores; i++) {
        _cpu_cores[i].actived = false;
        kfork_core_halt(i);
        flush_dcache();
        start_core(i);
        /* Bounded wait: a secondary that fails to come up (e.g. PSCI CPU_ON
         * RAS error) must not hang the boot core forever with IRQs off --
         * give up after ~1s and continue so the system stays reachable.
         * Use a pure busy delay: _delay_msec() spins on timer_read_sys_usec(),
         * which freezes here because the boot core runs with IRQs masked and
         * the PIT-tick time source cannot advance (hangs the bring-up). */
        /* _delay() is a plain decrement loop (~1-3ms per 1e6), so 100 rounds
         * gave an AP only ~100-300ms to reach actived. Under a busy host the
         * AP vCPU is not scheduled that fast, the boot core gave up, and the
         * AP still came up afterwards as a zombie core running tasks (seen
         * as a user-mode data abort in usbhostd on the "failed" core). Wait
         * long enough to tell slow from dead. */
        uint32_t wait = 0;
        while(!_cpu_cores[i].actived && wait < 1000) {
            _delay(1000000);
            wait++;
        }
        if(_cpu_cores[i].actived)
            printf(" %d", i);
        else
            printf(" %d:FAIL(st%d)", i, (int)arch_smp_ap_stage_get(i));
    }
    printf("\n");
#endif
    printf("kernel: SMP bring-up done\n");

    //printf("kernel: set timer(fps): %6d ... ", _kernel_config.timer_freq);
    timer_set_interval(0, _kernel_config.timer_freq); 
    printf("kernel: timer armed\n");
    //printf("[ok]\n");
    //printf("kernel: start init process     ...\n"
        //   "---------------------------------------------------\n");

#ifdef KERNEL_SMP
    arch_smp_report();
#endif
    arch_diag_stage(3);
    printf("kernel: enabling irq\n");
    __irq_enable();
    printf("kernel: irq enabled, parking boot core\n");
    halt();

    kfree_page(_kernel_info.vsyscall_info);
}
