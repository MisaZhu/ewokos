#ifndef KERNEL_H
#define KERNEL_H

#include <mm/mmu.h>
#include <kernel/boot.h>
#include <ewokos_config.h>

#define IPC_TIMEOUT_USEC 10000000 //ipc timeout as 10s
/*
 * Absolute cap on how long one in-flight request may stay parked (server or
 * worker blocked in a nested IPC/sleep/wait) even though the runnable-only
 * IPC_TIMEOUT_USEC counter is frozen for parked tasks. Without it a chain of
 * parked servers deadlocks forever: each waits on the next and no individual
 * request ever looks like a runaway.
 */
#define IPC_BLOCK_TIMEOUT_USEC 60000000 //parked ipc timeout as 60s
#define INTERRUPT_TIMEOUT_USEC 3000000 //interrupt timeout as 3s
#define KERNEL_PROC_RUN_RECOUNT_SEC   2
#define SCHEDULE_FREQ_DEF     512 // usecs (timer/schedule)

#define MIN_TASK_NUM  256
#define MAX_TASK_NUM  4096

typedef struct {
	uint32_t uptime_sec;
	uint64_t uptime_usec;
	vsyscall_info_t* vsyscall_info;
	page_dir_entry_t* kernel_vm;
} kernel_info_t;

extern kernel_info_t _kernel_info;

extern void set_vm(page_dir_entry_t* vm);


typedef struct {
	uint32_t timer_freq;	
	uint32_t cores;
	uint32_t uart_baud;

	uint32_t max_task_num;

	/* kernel.conf "contig_phy_range": span cap of the dma/shm contiguous
	   physical range, 0 = CONTIG_PHY_RANGE_DEFAULT */
	ewokos_addr_t contig_phy_range;
} kernel_conf_t;

extern kernel_conf_t _kernel_config;
extern void load_kernel_config(void);

/*
 * Arch hooks that keep the common kernel/kernel/src/kernel.c free of
 * architecture #if macros. Weak defaults live in kernel.c; the platform
 * override (if any) lives in kernel/platform/<arch>/arch/common/src/kernel_arch.c.
 */
/* boot banner + memory-layout dump (address widths are arch specific) */
extern void arch_show_config(void);
/* very early per-arch entry fixup before bss clear (x86 masks interrupts) */
extern void arch_kernel_entry_early(void);
/* install the kernel view into a fresh per-process address space (page-table
   layout is arch specific) */
extern void arch_set_proc_vm(page_dir_entry_t* vm);
/* publish kmalloc main-window growth (mapped=1) / shrink (mapped=0) of
   [vaddr, vaddr+pages*PAGE_SIZE) to every live process address space */
extern void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped);
/* resolve the logical core a secondary/AP core binds to during bring-up */
extern uint32_t arch_slave_resolve_core(uint32_t boot_core_id, uint32_t detected_cid);
/* switch this AP from the shared static _ap_boot_stack to its runtime SVC
 * stack (_core_svc_stacks[cid]); call only with the full kernel VM active.
 * Weak default (arm/riscv static stacks) calls cont(cid) straight through. */
extern void arch_ap_stack_handoff(uint32_t cid, void (*cont)(uint32_t)) __attribute__((noreturn));
/* initial user program; weak default in kernel/loadinit/sd/loadinit.c */
extern const char* arch_init_program(void);
/*
 * Bring-up stage/early-log hooks used by the shared kernel.  Weak no-op
 * defaults live in kernel/kernel/src/kernel.c; boards may override them to
 * record stage progress (arch_diag_stage: 3 timer armed, 4 first irq entry,
 * 5 first schedule) or dump an early board log buffer (arch_early_log_dump,
 * called once after arch_show_config()).
 */
extern void arch_early_log_dump(void);
extern void arch_diag_stage(uint32_t stage);
#ifdef KERNEL_SMP
/* Per-AP bring-up stage markers (1..7 from _slave_kernel_entry_c /
 * slave_kernel_continue); reported in the SMP core summary on failure. */
extern void arch_smp_ap_stage(uint32_t cid, uint32_t st);
extern uint32_t arch_smp_ap_stage_get(uint32_t cid);
#endif

#endif
