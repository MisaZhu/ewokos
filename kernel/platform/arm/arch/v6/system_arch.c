/*
 * ARMv6 (ARM1136/ARM1176 class) cache / TLB / address-space maintenance.
 *
 * Platform-specific implementation of the interfaces declared in
 * <kernel/system.h>. Reproduces the `#else` (non-aarch64, non-ARM_V7) branch
 * that used to live in the common kernel/kernel/src/system.c.
 *
 * Page-table walks are Non-cacheable and the non-ARM_V7 map_page/unmap_page
 * path does not publish descriptors per line, so flush_tlb() keeps the whole
 * D-cache clean ahead of the TLB invalidate: without it a dirty page-table
 * line would never reach memory. Unlike v5 (ARM926) this core implements
 * whole-cache clean ops, so __flush_dcache_all is a single c7,c14,0 and the
 * range helpers are real by-MVA loops rather than no-ops.
 */
#include <kernel/system.h>
#include <kernel/core.h>

extern void __flush_dcache_all(void);
extern void __invalidate_dcache_all(void);
extern void __invalidate_icache_all(void);
extern void __flush_tlb(void);
extern void __set_translation_table_base(ewokos_addr_t base);
extern void __dcache_clean_pou_range(uint32_t start, uint32_t end);
extern void __dcache_flush_poc_range(uint32_t start, uint32_t end);

void flush_dcache(void) {
    __flush_dcache_all();
}

void invalidate_dcache(void) {
    __invalidate_dcache_all();
}

void invalidate_icache_all(void) {
    __invalidate_icache_all();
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

/* Data-page maintenance for the RCU rendezvous: publish the D-cache and
 * drop local translations; the I-cache sweep is code-load's job. */
void flush_tlb_local(void) {
    flush_dcache();
    __flush_tlb();
}

/* No per-line publish on this platform: fall back to the full flush_tlb(). */
void flush_tlb_nosweep(void) {
    flush_tlb();
}

void dcache_clean_code_range(const void* start, uint32_t size) {
    if(size == 0)
        return;
    __dcache_clean_pou_range((uint32_t)start, (uint32_t)start + size);
}

void dcache_flush_range(const void* start, uint32_t size) {
    if(size == 0)
        return;
    __dcache_flush_poc_range((uint32_t)start, (uint32_t)start + size);
}

int arch_cache_op(const void* start, uint32_t size, uint32_t op) {
    (void)start;
    (void)size;
    (void)op;
    return -1;
}

void flush_tlb_addr(ewokos_addr_t addr) {
    /* ARMv5/v6 lack the ARMv7 table-line publish path, so keep the original
     * whole D-cache clean plus TLB invalidate; a bare TLBI would leave dirty
     * page tables unpublished. */
    (void)addr;
    flush_tlb();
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
#ifdef ARM_V6
    __asm__("MOV r0, #0; MCR p15,0,R0,c7,c0,4");
#else
    __asm__("WFI");
#endif
}
