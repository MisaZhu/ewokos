#ifndef CPU_CORE_H
#define CPU_CORE_H

#include <stdint.h>
#include <kernel/proc.h>
#include <sysinfo.h>

#ifdef KERNEL_SMP

#define CPU_MAX_CORES MAX_CORE_NUM
/* One 16K SVC stack per core; AP stacks are kmalloc'd at boot from the
 * actual core count, the boot core keeps the static linker slot. */
#define CORE_SVC_STACK_SIZE 0x4000
extern ewokos_addr_t _core_svc_stacks[CPU_MAX_CORES];
extern void     mcore_lock(int32_t* v);
extern void     mcore_unlock(int32_t* v);
extern uint32_t get_core_id(void);
extern uint32_t get_cpu_cores(void);
extern void     start_core(uint32_t core_id);
extern void     cpu_core_ready(uint32_t core_id);
extern void     arch_smp_report(void);
#else

#define CPU_MAX_CORES 1
#define get_core_id() 0
#define get_cpu_cores() 1

/* A single core needs no inter-core exclusion. Callers still save and
 * restore local IRQ state around data shared with interrupt handlers. */
static inline void mcore_lock(int32_t* v) { (void)v; }
static inline void mcore_unlock(int32_t* v) { (void)v; }

#endif

typedef struct {
	volatile uint32_t actived;
	volatile uint32_t need_resched;
	/* RCU-lite: generation this core last stamped at a quiescent state
	 * (context switch, kernel->user return, idle entry). See kernel/rcu.h. */
	volatile uint32_t rcu_gp_seen;
	proc_t* idle_proc;
} core_t;

extern core_t _cpu_cores[CPU_MAX_CORES];

#endif
