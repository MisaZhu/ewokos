.global __core_id
__core_id:
	mrc p15, 0, r0, c0, c0, 5
	and r0, r0, #0xff
	mov pc, lr

#define ENTRY(symbol)                    \
        .globl  symbol;                  \
        .type   symbol, function;        \
symbol:
#define ENDPROC(x)

/*
 *    v7_flush_dcache_all()
 *
 *    Flush the whole D-cache.
 *
 *    Corrupted registers: r0-r5, r7, r9-r11
 *
 *    Note: copied from arch/arm/mm/cache-v7.S of Linux 4.4
 */
ENTRY(__v7_flush_dcache_all)
    dmb                               @ ensure ordering with previous memory accesses
    mrc    p15, 1, r0, c0, c0, 1      @ read clidr
    mov    r3, r0, lsr #23            @ move LoC into position
    ands    r3, r3, #7 << 1           @ extract LoC*2 from clidr
    beq    finished                   @ if loc is 0, then no need to clean
start_flush_levels:
    mov    r10, #0                    @ start clean at cache level 0
flush_levels:
    add    r2, r10, r10, lsr #1       @ work out 3x current cache level
    mov    r1, r0, lsr r2             @ extract cache type bits from clidr
    and    r1, r1, #7                 @ mask of the bits for current cache only
    cmp    r1, #2                     @ see what cache we have at this level
    blt    skip                       @ skip if no cache, or just i-cache
    mcr    p15, 2, r10, c0, c0, 0     @ select current cache level in cssr
    isb                               @ isb to sych the new cssr&csidr
    mrc    p15, 1, r1, c0, c0, 0      @ read the new csidr
    and    r2, r1, #7                 @ extract the length of the cache lines
    add    r2, r2, #4                 @ add 4 (line length offset)
    movw    r4, #0x3ff
    ands    r4, r4, r1, lsr #3        @ find maximum number on the way size
    clz    r5, r4                     @ find bit position of way size increment
    movw    r7, #0x7fff
    ands    r7, r7, r1, lsr #13       @ extract max number of the index size
loop1:
    mov    r9, r7                     @ create working copy of max index
loop2:
    orr    r11, r10, r4, lsl r5       @ factor way and cache number into r11


    orr    r11, r11, r9, lsl r2       @ factor index number into r11


    mcr    p15, 0, r11, c7, c14, 2    @ clean & invalidate by set/way
    subs    r9, r9, #1                @ decrement the index
    bge    loop2
    subs    r4, r4, #1                @ decrement the way
    bge    loop1
skip:
    /* Cortex-A7 erratum 814220: complete this level before an outer-level
     * set/way operation can overtake it. A DSB only at finished is too late. */
    dsb
    add    r10, r10, #2               @ increment cache number
    cmp    r3, r10
    bgt    flush_levels
finished:
    mov    r10, #0                    @ swith back to cache level 0
    mcr    p15, 2, r10, c0, c0, 0     @ select current cache level in cssr
    dsb
    isb
    bx    lr
ENDPROC(__v7_flush_dcache_all)

ENTRY(__flush_dcache_all)
    stmfd    sp!, {r4-r5, r7, r9-r11, lr}

    bl    __v7_flush_dcache_all
    ldmfd    sp!, {r4-r5, r7, r9-r11, lr}

    bx    lr
ENDPROC(__flush_dcache_all)

/*
 *    v7_invalidate_dcache_all()
 *
 *    Invalidate the whole D-cache.
 *
 *    Corrupted registers: r0-r5, r7, r9-r11
 *
 *    Note: copied from __v7_flush_dcache_all above with
 *    mcr     p15, 0, r11, c7, c14, 2
 *    Replaced with:
 *    mcr     p15, 0, r11, c7, c6, 2
 */

ENTRY(__v7_invalidate_dcache_all)
    dmb                             @ ensure ordering with previous memory accesses
    mrc    p15, 1, r0, c0, c0, 1    @ read clidr
    mov    r3, r0, lsr #23          @ move LoC into position
    ands    r3, r3, #7 << 1         @ extract LoC*2 from clidr
    beq    inval_finished           @ if loc is 0, then no need to clean
    mov    r10, #0                  @ start clean at cache level 0
inval_levels:
    add    r2, r10, r10, lsr #1     @ work out 3x current cache level
    mov    r1, r0, lsr r2           @ extract cache type bits from clidr
    and    r1, r1, #7               @ mask of the bits for current cache only
    cmp    r1, #2                   @ see what cache we have at this level
    blt    inval_skip               @ skip if no cache, or just i-cache
    mcr    p15, 2, r10, c0, c0, 0   @ select current cache level in cssr
    isb                             @ isb to sych the new cssr&csidr
    mrc    p15, 1, r1, c0, c0, 0    @ read the new csidr
    and    r2, r1, #7               @ extract the length of the cache lines
    add    r2, r2, #4               @ add 4 (line length offset)
    movw    r4, #0x3ff
    ands    r4, r4, r1, lsr #3      @ find maximum number on the way size
    clz    r5, r4                   @ find bit position of way size increment
    movw    r7, #0x7fff
    ands    r7, r7, r1, lsr #13     @ extract max number of the index size
inval_loop1:
    mov    r9, r7                   @ create working copy of max index
inval_loop2:
    orr    r11, r10, r4, lsl r5     @ factor way and cache number into r11


    orr    r11, r11, r9, lsl r2     @ factor index number into r11


    mcr    p15, 0, r11, c7, c6, 2   @ invalidate by set/way
    subs    r9, r9, #1              @ decrement the index
    bge    inval_loop2
    subs    r4, r4, #1              @ decrement the way
    bge    inval_loop1
inval_skip:
    dsb                           @ Cortex-A7 erratum 814220: order cache levels
    add    r10, r10, #2             @ increment cache number
    cmp    r3, r10
    bgt    inval_levels
inval_finished:
    mov    r10, #0                  @ swith back to cache level 0
    mcr    p15, 2, r10, c0, c0, 0   @ select current cache level in cssr
    dsb
    isb
    bx    lr
ENDPROC(__v7_invalidate_dcache_all)

ENTRY(__invalidate_dcache_all)
    stmfd    sp!, {r4-r5, r7, r9-r11, lr}
    bl    __v7_invalidate_dcache_all
    ldmfd    sp!, {r4-r5, r7, r9-r11, lr}
    bx    lr
ENDPROC(__invalidate_dcache_all)

 /*
 * Invalidate the entire instruction cache (ARMv7-A 32-bit implementation)
 * Clobbers: r0
 */
.global __invalidate_icache_all
__invalidate_icache_all:
    // 1. Invalidate the entire instruction cache.
    mov     r0, #0
    mcr     p15, 0, r0, c7, c5, 0   // ICIALLU - Invalidate all I-cache
    // 2. Make sure the operation completes.
    dsb
    isb
    // 3. Return.
    bx      lr

.global __flush_tlb
__flush_tlb:
	/* Page-table changes must reach every running core; the DSB completes
	 * the invalidation before the ISB resynchronizes instruction fetch. */
	mov r0, #0
	dsb
#ifdef KERNEL_SMP
	mcr p15, 0, r0, c8, c3, 0    // TLBIALLIS
#else
	mcr p15, 0, r0, c8, c7, 0    // TLBIALL
#endif
	dsb
	isb
	bx lr

.global __set_translation_table_base
__set_translation_table_base:
	/* Restore the historical TTBR0 attributes: IRGN/RGN=0, so the walker
	 * reads the published page tables directly from memory.
	 * TTBCR.N=0 and L1 is 16KB aligned; the caller must clean the tables
	 * to PoC first. ASIDs are disabled, so the previous address space's
	 * global entries on this core must be purged before returning to
	 * user mode. */
	dsb
	mcr p15, 0, r0, c2, c0, 0
	isb
	mov r0, #0
	mcr p15, 0, r0, c13, c0, 1   // CONTEXTIDR = 0
	mcr p15, 0, r0, c8, c7, 0    // TLBIALL: a switch only affects this core
	mcr p15, 0, r0, c7, c5, 6    // BPIALL
	dsb
	isb
	bx lr

/*
 * void __set_translation_table_base_asid(ewokos_addr_t base, uint32_t asid)
 * ASID-tagged address-space switch with no TLBI. User-half PTEs are non-global
 * (map_page sets nG for VA < KERNEL_BASE) and are tagged with CONTEXTIDR.ASID,
 * so switching spaces only needs TTBR0 and CONTEXTIDR updated: the outgoing
 * space's user entries stop matching and stay warm for when it runs again,
 * while the shared kernel half stays global and identical in every space.
 * CONTEXTIDR.ASID is 8 bits and proc_space_asid() = pde_index+1 reserves 0, so
 * the caller only takes this path for 1 <= asid < 256 and otherwise falls back
 * to the full-TLBIALL switch.
 *
 * Changing the ASID follows the ARMv7 two-register hazard sequence: park
 * CONTEXTIDR on the reserved ASID 0, context-synchronize, write the new TTBR0,
 * then publish the real ASID, with an isb between each step. The caller has
 * already cleaned the new table to PoC (the walk is Non-cacheable, IRGN/RGN=0)
 * and keeps the switch-time D-cache sweep that non-coherent DMA/graphics
 * doorbells rely on; the leading dsb drains prior stores before the writes.
 * Clobbers r2.
 */
.global __set_translation_table_base_asid
__set_translation_table_base_asid:
	dsb
	mov r2, #0
	mcr p15, 0, r2, c13, c0, 1   // CONTEXTIDR.ASID = 0 (reserved)
	isb
	mcr p15, 0, r0, c2, c0, 0    // TTBR0 = base
	isb
	mcr p15, 0, r1, c13, c0, 1   // CONTEXTIDR.ASID = asid
	isb
	bx lr

/*
 * void __flush_tlb_asid(uint32_t asid)
 * Drop every TLB entry tagged with one ASID on all cores of the inner-shareable
 * domain (TLBIASIDIS, Rt = ASID). Used when a pde slot - and thus its ASID - is
 * reassigned or its page tables are freed, so a recycled ASID never resolves
 * through the previous owner's leftovers.
 */
.global __flush_tlb_asid
__flush_tlb_asid:
	dsb
	mcr p15, 0, r0, c8, c3, 2    // TLBIASIDIS
	dsb
	isb
	mov pc, lr

/*
 * Invalidate the whole I-cache on every core of the inner-shareable domain
 * (ICIALLUIS). Used after loading code so a core other than the loader does
 * not fetch stale instructions from a reused physical page.
 */
.global __invalidate_icache_all_is
__invalidate_icache_all_is:
	mov r0, #0
	mcr p15, 0, r0, c7, c1, 0    // ICIALLUIS
	dsb
	isb
	mov pc, lr

/*
 * void __dcache_flush_poc_range(uint32_t start, uint32_t end)
 * Clean & invalidate a VA range to the point of coherency (DCCIMVAC), for
 * data the kernel wrote through a cacheable alias that a non-coherent master
 * (VC4 g2d, dma engine) or a Non-Cacheable alias will read from DRAM. Mirrors
 * aarch64 DC CIVAC. Line size from CTR.DminLine. Caller guarantees start<end.
 */
.global __dcache_flush_poc_range
__dcache_flush_poc_range:
	mrc p15, 0, r2, c0, c0, 1    // read CTR
	lsr r2, r2, #16
	and r2, r2, #0xf             // DminLine: log2(words)
	mov r3, #4
	lsl r3, r3, r2               // line size in bytes = 4 << DminLine
	sub r2, r3, #1
	bic r0, r0, r2               // align start down to a line
1:	mcr p15, 0, r0, c7, c14, 1   // DCCIMVAC
	add r0, r0, r3
	cmp r0, r1
	blo 1b
	dsb
	mov pc, lr

/*
 * void __dcache_clean_pou_range(uint32_t start, uint32_t end)
 * Clean freshly written code to the point of unification (DCCMVAU) so an
 * instruction fetch that does not snoop the L1 D-cache sees it. Mirrors
 * aarch64 DC CVAU. Caller guarantees start<end.
 */
.global __dcache_clean_pou_range
__dcache_clean_pou_range:
	mrc p15, 0, r2, c0, c0, 1    // read CTR
	lsr r2, r2, #16
	and r2, r2, #0xf             // DminLine: log2(words)
	mov r3, #4
	lsl r3, r3, r2               // line size in bytes = 4 << DminLine
	sub r2, r3, #1
	bic r0, r0, r2               // align start down to a line
1:	mcr p15, 0, r0, c7, c11, 1   // DCCMVAU
	add r0, r0, r3
	cmp r0, r1
	blo 1b
	dsb
	mov pc, lr

.global __set_vector_table
__set_vector_table:
    mov pc, lr

.global __irq_enable
__irq_enable:
	mrs r0, cpsr
	bic r0, r0, #0x80
	msr cpsr_c, r0
	mov pc, lr

.global __irq_disable
__irq_disable:
	mrs r0, cpsr
	orr r0, r0, #0x80
	msr cpsr_c, r0
	mov pc, lr

.global __int_off
__int_off:
	mrs r0, cpsr
	mov r1, r0
	orr r1, r1, #0x80
	msr cpsr_c, r1
	mov pc, lr

.global __int_on
__int_on:
	msr cpsr_c, r0
	mov pc, lr

.global __smp_lock
__smp_lock:
	ldrex r1, [r0]
	cmp r1, #0x0
	WFENE
	bne __smp_lock
	mov r1, #1
	strex r2, r1, [r0]
	cmp r2, #0x0
	bne __smp_lock
	DMB
	bx lr

.global __smp_unlock
__smp_unlock:
	mov r1, #0x0
	DMB
	str r1, [r0]
	DSB
	SEV
	bx lr

#ifdef KERNEL_SMP
/*
 * arch_ap_stack_handoff(cid, cont): swap this AP off the shared static
 * _ap_boot_stack onto its kmalloc'd per-core SVC stack (top published in
 * _core_svc_stacks by the boot core) and tail-call cont(cid).  Runs after
 * the full kernel VM is active, so both the table and the stack tops are
 * mapped high-half addresses.  r0 (cid) is preserved for cont.
 */
.global arch_ap_stack_handoff
arch_ap_stack_handoff:
	ldr r2, =_core_svc_stacks
	ldr sp, [r2, r0, lsl #2]
	bx r1
#endif
