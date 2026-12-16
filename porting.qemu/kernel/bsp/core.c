#include <kernel/core.h>
#include <kernel/system.h>

#ifdef KERNEL_SMP

extern void gic_v3_core_init(uint32_t core);
extern uint32_t psci_affinity_info(uint32_t core_id);

void cpu_core_ready(uint32_t core_id) {
    gic_v3_core_init(core_id);
    set_vector_table(&interrupt_table_start);
    ipi_enable(core_id);
    __irq_enable();
}

/* Read the core count the firmware actually backs at boot: PSCI
   AFFINITY_INFO answers 0(on)/1(off) for present MPIDRs and a negative
   error for absent ones, so walk the linear affinity ids (QEMU virt maps
   core_id straight to MPIDR, same convention as start_core) until the
   first absent core. No compile-time core count: one kernel image boots
   any -smp. Clamped to the kernel's CPU_MAX_CORES slot capacity. */
inline uint32_t get_cpu_cores(void) {
    static uint32_t cores = 0;
    if(cores != 0)
        return cores;
    uint32_t n = 1;
    while(n < CPU_MAX_CORES && (int32_t)psci_affinity_info(n) >= 0)
        n++;
    cores = n;
    return cores;
}

#endif