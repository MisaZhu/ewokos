#ifndef X86_SMP_H
#define X86_SMP_H

#define X86_VECTOR_TIMER     0x20
#define X86_VECTOR_MSI_BASE  0x40
#define X86_VECTOR_MSI_TOP   0x80
#define X86_VECTOR_IPI       0xF0
#define X86_VECTOR_TLB       0xF1
#define X86_VECTOR_SPURIOUS  0xFF

#define X86_AP_TRAMPOLINE_PADDR 0x7000

/* Cross-core TLB invalidation.  A CR3 reload only flushes the core that
 * executes it, so a page-table change (RW->RO downgrade, COW un-share, page
 * free + reuse) leaves every other core holding a stale translation.  The
 * BSP owns the LAPIC and implements these; the arch layer provides weak
 * no-op defaults so a UP board links unchanged. */
void x86_tlb_shootdown(void);
void x86_tlb_shootdown_ack(void);

#endif
