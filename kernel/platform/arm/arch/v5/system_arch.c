/*
 * ARMv5 (legacy arm32) cache / TLB / address-space maintenance.
 *
 * Platform-specific implementation of the interfaces declared in
 * <kernel/system.h>. Reproduces the `#else` (non-aarch64, non-ARM_V7) branch
 * that used to live in the common kernel/kernel/src/system.c.
 *
 * ARMv5/v6 lack the ARMv7 per-line table publish path: the walk is
 * Non-cacheable, so a bare TLBI would leave dirty page tables unpublished and
 * flush_tlb() keeps the original whole D-cache clean.
 *
 * ARM926 caches are VIVT: a line filled through the kernel P2V alias is not
 * visible to a load at the user VA of the same page and vice versa. Every
 * table change and every address-space switch therefore does a full
 * clean+invalidate, and the range helpers below clean by the alias MVA so the
 * exec path does not have to rely on an incidental sweep further down.
 */
#include <kernel/system.h>
#include <kernel/core.h>

extern void __flush_dcache_all(void);
extern void __invalidate_dcache_all(void);
extern void __invalidate_icache_all(void);
extern void __dcache_clean_range(ewokos_addr_t start, ewokos_addr_t end);
extern void __dcache_flush_range(ewokos_addr_t start, ewokos_addr_t end);
extern void __flush_tlb(void);
extern void __set_translation_table_base(ewokos_addr_t base);

void flush_dcache(void) {
    __flush_dcache_all();
}

void invalidate_dcache(void) {
    __invalidate_dcache_all();
}

void invalidate_icache_all(void) {
    /*
     * Called once at the end of proc_load_image. The loader cleaned only the
     * executable segments by range; the RW segments it wrote through the
     * kernel alias still sit dirty under alias VAs where user-VA loads never
     * hit. Push the whole D-cache out first so the image is complete in
     * memory even when the exec'ing process resumes without a table switch.
     */
    __flush_dcache_all();
    __invalidate_icache_all();
}

void flush_tlb(void) {
    /* __flush_tlb drops the I-cache before the TLB */
    flush_dcache();
    __flush_tlb();
}

/* UP-only arch: identical to flush_tlb (no remote side to skip). */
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
    __dcache_clean_range((ewokos_addr_t)start, (ewokos_addr_t)start + size);
}

void dcache_flush_range(const void* start, uint32_t size) {
    if(size == 0)
        return;
    __dcache_flush_range((ewokos_addr_t)start, (ewokos_addr_t)start + size);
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
    /*
     * cpu_arm926_switch_mm order: write back and drop the outgoing space's
     * lines while its translations are still live, then move the table
     * pointer, then invalidate I-cache and TLB.
     */
    flush_dcache();
    __set_translation_table_base(tlb_base);
    __flush_tlb();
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

/*
 * GCC lowers __sync_synchronize() to an out-of-line call on ARMv5/v6 (there is
 * no DMB instruction below ARMv7), but arm-none-eabi libgcc does not ship the
 * helper, so proc.c's vsyscall seqlock store-release fence fails to link. On
 * ARMv7+ the same builtin inlines to `dmb`, which is why only this legacy
 * target needs a definition.
 *
 * This board is single-core, so a compiler barrier alone would already order
 * the seqlock stores against each other, but issue the CP15 drain-write-buffer
 * (DSB) as well: it makes the fence a true full barrier for any DMA/other
 * observer and matches what GCC inlines on ARMv7+. Runs once per tick, so the
 * cost is irrelevant. The dummy Rd operand is bound to a register the compiler
 * picks (the DSB encoding ignores its value, ARM ARM says SBZ) rather than
 * hard-coding r0, which would silently clobber a live value in the caller.
 */
void __sync_synchronize(void) {
    uint32_t tmp = 0;
    __asm__ __volatile__("mcr p15, 0, %0, c7, c10, 4" :: "r"(tmp) : "memory");
}

/*
 * GCC lowers __atomic_load_n()/__atomic_store_n() on 4-byte objects to
 * out-of-line __atomic_load_4/__atomic_store_4 calls below ARMv6 (no LDREX,
 * no DMB), and the freestanding kernel links no libatomic. The RCU
 * publication helpers (rcu_dereference/rcu_assign_pointer) need them.
 * This board is single-core and every reader runs with interrupts disabled,
 * so a compiler barrier orders the access against the rest of the critical
 * section; the release store additionally drains the write buffer like the
 * seqlock fence above so any DMA observer sees published data in order.
 */
uint32_t __atomic_load_4(const volatile void* ptr, int memmodel) {
    (void)memmodel;
    uint32_t v = *(const volatile uint32_t*)ptr;
    __asm__ __volatile__("" ::: "memory");
    return v;
}

void __atomic_store_4(volatile void* ptr, uint32_t val, int memmodel) {
    if(memmodel != __ATOMIC_RELAXED)
        __sync_synchronize();
    *(volatile uint32_t*)ptr = val;
    __asm__ __volatile__("" ::: "memory");
}
