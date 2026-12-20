/*
 * x86_64 cache / TLB / address-space maintenance.
 *
 * Platform-specific implementation of the interfaces declared in
 * <kernel/system.h>. Reproduces the `__x86_64__` branch that used to live in
 * the common kernel/kernel/src/system.c. x86 has hardware-coherent WB memory
 * (MESI + snoop DMA), so the range-based clean/flush helpers are no-ops and
 * there is no ASID tagging: single-page invalidation uses INVLPG and the
 * switch path is a plain CR3 reload - a full TLB invalidation on its own,
 * with no WBINVD / whole-cache sweep needed on coherent WB memory.
 */
#include <kernel/system.h>
#include <kernel/core.h>

extern void __flush_dcache_all(void);
extern void __invalidate_dcache_all(void);
extern void __flush_tlb(void);
extern void __set_translation_table_base(ewokos_addr_t base);
#ifdef KERNEL_SMP
extern void __invalidate_icache_all(void);
#endif

void flush_dcache(void) {
    __flush_dcache_all();
}

void invalidate_dcache(void) {
    __invalidate_dcache_all();
}

void invalidate_icache_all(void) {
#ifdef KERNEL_SMP
    __invalidate_icache_all();
#endif
}

/* boot.S calls these before runtime init.  Boards with a multiboot parser
 * provide a strong implementation; the generic x86 fallbacks keep other
 * targets linkable when no multiboot handover is used. */
__attribute__((weak)) void x86_multiboot_setup(void) {
}

__attribute__((weak)) void x86_multiboot2_setup(void) {
}

/* Weak no-ops: a board that has not wired up cross-core invalidation keeps
 * the historical local-only behaviour instead of failing to link. */
__attribute__((weak)) void x86_tlb_shootdown(void) {
}

__attribute__((weak)) void x86_tlb_shootdown_ack(void) {
}

void flush_tlb(void) {
    /* Coherent WB memory needs no WBINVD / whole-cache sweep, but a CR3
     * reload is local to this core: the other cores must invalidate too. */
    __flush_tlb();
    x86_tlb_shootdown();
}

/* Local CR3 reload only: the shootdown IPI cannot be answered by cores
 * parked in the RCU expedited rendezvous. */
void flush_tlb_local(void) {
    __flush_tlb();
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

int arch_cache_op(const void* start, uint32_t size, uint32_t op) {
    (void)start;
    (void)size;
    (void)op;
    return -1;
}

void flush_tlb_addr(ewokos_addr_t addr) {
    /* Local only: this is called per page inside mapping loops (shm segment
     * setup), where a cross-core IPI per page would be a storm.  Those are
     * fresh mappings no other core has cached; invalidating an *existing*
     * range goes through flush_tlb_range()/flush_tlb(), which do shoot down. */
    __asm__ volatile("invlpg (%0)" :: "r"(addr) : "memory");
}

void flush_tlb_range(ewokos_addr_t start, uint32_t pages) {
    for (uint32_t i = 0; i < pages; i++, start += PAGE_SIZE) {
        __asm__ volatile("invlpg (%0)" :: "r"(start) : "memory");
    }
    x86_tlb_shootdown();
}

void set_translation_table_base(ewokos_addr_t tlb_base) {
    /* Loading CR3 already invalidates non-global TLB entries; an extra
     * flush_tlb() would only repeat the reload. */
    __set_translation_table_base(tlb_base);
}

void set_translation_table_base_asid(ewokos_addr_t tlb_base, uint32_t asid) {
    (void)asid;
    set_translation_table_base(tlb_base);
}

void flush_tlb_asid(uint32_t asid) {
    (void)asid;
}

void wfi(void) {
    __asm__ volatile("hlt");
}
