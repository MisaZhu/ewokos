/*
 * RISC-V (rv64) cache / TLB / address-space maintenance.
 *
 * Platform-specific implementation of the interfaces declared in
 * <kernel/system.h>. Reproduces the `__riscv` branch that used to live in the
 * common kernel/kernel/src/system.c. RISC-V has no ASID tagging wired into the
 * switch path here and no per-line publish, so the range helpers are no-ops and
 * flush_tlb_nosweep()/flush_tlb_addr() fall back to the full flush semantics.
 */
#include <kernel/system.h>
#include <kernel/core.h>

extern void __flush_dcache_all(void);
extern void __flush_tlb(void);
extern void __set_translation_table_base(ewokos_addr_t base);
#ifdef KERNEL_SMP
extern void __invalidate_icache_all(void);
#endif

void flush_dcache(void) {
    __flush_dcache_all();
}

__attribute__((weak)) void invalidate_dcache(void) {
    /* The shared RV64 port uses coherent memory. A BSP with non-coherent
       DMA must provide the corresponding cache maintenance operations. */
    __asm__ volatile("fence rw, rw" ::: "memory");
}

void invalidate_icache_all(void) {
#ifdef KERNEL_SMP
    __invalidate_icache_all();
#endif
}

void flush_tlb(void) {
#ifdef KERNEL_SMP
    flush_dcache();
    invalidate_icache_all();
    __flush_tlb();
#else
    flush_dcache();
    __flush_tlb();
#endif
}

void flush_tlb_nosweep(void) {
    flush_tlb();
}

void dcache_clean_code_range(const void* start, uint32_t size) {
    (void)start;
    (void)size;
}

void dcache_flush_range(const void* start, uint32_t size) {
    (void)start;
    (void)size;
}

void flush_tlb_addr(ewokos_addr_t addr) {
    __asm__ volatile("sfence.vma %0" :: "r"(addr) : "memory");
}

void set_translation_table_base(ewokos_addr_t tlb_base) {
    __set_translation_table_base(tlb_base);
    flush_tlb();
}

void set_translation_table_base_asid(ewokos_addr_t tlb_base, uint32_t asid) {
    (void)asid;
    set_translation_table_base(tlb_base);
}

void flush_tlb_asid(uint32_t asid) {
    (void)asid;
}

void wfi(void) {
    __asm__("WFI");
}
