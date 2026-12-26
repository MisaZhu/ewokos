#include <kernel/core.h>
#include <kernel/system.h>
#include <mm/mmu.h>
#ifndef __aarch64__
#include <gic.h>
#endif
#include "virt_mpidr.h"

#ifdef KERNEL_SMP

extern uint32_t psci_affinity_info(uint32_t mpidr);

void cpu_core_ready(uint32_t core_id) {
#ifdef __aarch64__
    extern void gic_v3_core_init(uint32_t core);
    gic_v3_core_init(core_id);
#else
    /* arm32 GICv2: re-run distributor/CPU-interface init on the AP. */
    gic_init((void*)MMIO_BASE, (void*)(MMIO_BASE + 0x10000));
#endif
    set_vector_table(&interrupt_table_start);
    ipi_enable(core_id);
    __irq_enable();
}

/* Read the core count the firmware actually backs at boot: PSCI
   AFFINITY_INFO answers 0(on)/1(off) for present MPIDRs and a negative
   error for absent ones, so walk the logical core ids until the first
   absent core. On aarch64 the id must be translated to QEMU virt's packed
   MPIDR (16 cores per Aff1, same convention as start_core); a raw linear
   walk stops at 16 because MPIDR 0x10 is not backed. No compile-time core
   count: one kernel image boots any -smp. Clamped to the kernel's
   CPU_MAX_CORES slot capacity. */
inline uint32_t get_cpu_cores(void) {
    static uint32_t cores = 0;
    if(cores != 0)
        return cores;
    uint32_t n = 1;
#ifdef __aarch64__
    while(n < CPU_MAX_CORES && (int32_t)psci_affinity_info(VIRT_CORE_TO_MPIDR(n)) >= 0)
        n++;
#else
    /* ARM32 virt: GICv2, 8 CPUs max, MPIDR Aff0 is the linear cpu id. */
    while(n < CPU_MAX_CORES && (int32_t)psci_affinity_info(n) >= 0)
        n++;
#endif
    cores = n;
    return cores;
}

#endif