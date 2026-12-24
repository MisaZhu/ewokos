#ifndef SYSTEM_H
#define SYSTEM_H

#include <stdint.h>
#include <ewokos_config.h>
extern uint32_t interrupt_table_start;
extern uint32_t interrupt_table_end;

extern void __set_vector_table(ewokos_addr_t);
extern void __irq_enable(void);
extern void __irq_disable(void);

extern uint32_t __int_off(void);
extern void __int_on(uint32_t);

extern void _delay(uint32_t count);
extern void _delay_usec(uint64_t count);
extern void _delay_msec(uint32_t count);

extern void set_vector_table(ewokos_addr_t); 
extern void set_translation_table_base(ewokos_addr_t);
/* per-space switch: asid 0 means "no ASID, flush on switch" */
extern void set_translation_table_base_asid(ewokos_addr_t, uint32_t asid);
extern void flush_tlb(void);
/* Local-core TLB invalidate only, never a software remote round-trip. For
 * RCU expedited rendezvous participants (parked cores cannot answer a
 * synchronous SBI/IPI shootdown) and for page_move under the rendezvous,
 * where every other core is parked with its TLB already dropped. Archs
 * whose flush_tlb is hardware-broadcast (aarch64) or local-only may alias
 * it; riscv/x86 must skip their remote fence/shootdown here. */
extern void flush_tlb_local(void);
/* TLB-only invalidate after map_page/unmap_page already published the changed
 * descriptors to PoC (ARMv7) or the walk is PIPT-coherent (aarch64): skips the
 * whole-D-cache sweep and I-cache drop. Data mappings only - never for bulk or
 * board-level table copies, and not a substitute for the switch-time sweep. */
extern void flush_tlb_nosweep(void);
extern void flush_tlb_addr(ewokos_addr_t);
/* Invalidate `pages` PAGE_SIZE-aligned pages after all PTE stores. Completes
 * before return, including remote CPUs wherever flush_tlb_addr does. Callers
 * must retain backing pages/tables and serialize map/unmap until completion.
 * This batches invalidation only; it does not implement break-before-make. */
extern void flush_tlb_range(ewokos_addr_t start, uint32_t pages);
extern void flush_tlb_asid(uint32_t asid);
extern void flush_dcache(void);
extern void invalidate_dcache(void);
/* code-load coherency: clean written code to PoU, then drop the I-cache */
extern void dcache_clean_code_range(const void* start, uint32_t size);
extern void dcache_flush_range(const void* start, uint32_t size);
extern void dcache_inval_range(const void* start, uint32_t size);
extern void invalidate_icache_all(void);
/* SYS_CACHE_OP's per-line data cache operation on a kernel address range.
   Returns 0 when the range was operated on, -1 when this architecture has no
   such operation. */
#define ARCH_CACHE_OP_CLEAN        0u
#define ARCH_CACHE_OP_INVAL        1u
#define ARCH_CACHE_OP_CLEAN_INVAL  2u
extern int arch_cache_op(const void* start, uint32_t size, uint32_t op);

#ifdef KERNEL_SMP
#include <kernel/smp/ipi.h>
#include <sysinfo.h>

#ifdef __aarch64__
extern int kernel_try_pin(unsigned core);
extern void kernel_unpin(unsigned core);
#endif
extern void kernel_lock_init(void);
extern int32_t kernel_lock_check(void);
extern void kernel_lock(void);
extern void kernel_unlock(void);
/* Hold-site tagging for SYS_KLOCK_STATS attribution (see system.c). */
extern void kernel_lock_site(uint32_t site);
extern uint32_t kernel_lock_site_get(void);
/* Snapshot (and optionally reset) the BKL hold/wait counters. The caller
 * must hold kernel_lock so the copy is consistent. */
extern void kernel_lock_stats(klock_stats_t* out, int reset);
#else
#define kernel_lock_init()
#define kernel_lock_check() 0
#define kernel_lock()
#define kernel_unlock()
#define kernel_lock_site(site) do { (void)(site); } while(0)
#define kernel_lock_site_get() 0u
#endif

extern void halt(void);
extern void wfi(void);
#endif
