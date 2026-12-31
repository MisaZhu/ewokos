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
#include <kernel/hw_info.h>
#include <mm/mmu.h>
#ifdef KERNEL_SMP
#include <sbi.h>
#endif

extern void __flush_dcache_all(void);
extern void __invalidate_icache_all(void);
extern void __flush_tlb(void);
extern void __set_translation_table_base(ewokos_addr_t base);

/* Set by the board BSP when the cores implement Zicbom cache maintenance
 * (e.g. K3 X100, RVA23).  Stays 0 on QEMU and cores without the extension,
 * where the encodings below would trap. */
int riscv_thead_cmo = 0;

#define THEAD_CMO_LINE 64u
/* cbo.inval/clean/flush a0 (Zicbom, rs1 fixed a0) */
#define THEAD_CVA_A0   ".long 0x0015200f"   /* cbo.clean  */
#define THEAD_IVA_A0   ".long 0x0005200f"   /* cbo.inval  */
#define THEAD_CIVA_A0  ".long 0x0025200f"   /* cbo.flush  */

static void thead_cmo_range(const void* start, uint32_t size, uint32_t op) {
    uintptr_t a = (uintptr_t)start & ~(uintptr_t)(THEAD_CMO_LINE - 1);
    uintptr_t end = (uintptr_t)start + size;
    for(; a < end; a += THEAD_CMO_LINE) {
        register uintptr_t a0 __asm__("a0") = a;
        if(op == ARCH_CACHE_OP_CLEAN)
            __asm__ volatile(THEAD_CVA_A0 :: "r"(a0) : "memory");
        else if(op == ARCH_CACHE_OP_INVAL)
            __asm__ volatile(THEAD_IVA_A0 :: "r"(a0) : "memory");
        else
            __asm__ volatile(THEAD_CIVA_A0 :: "r"(a0) : "memory");
    }
    __asm__ volatile("fence iorw, iorw" ::: "memory");
}
#ifdef KERNEL_SMP
/* BSP-provided logical core -> physical hartid (SBI masks are physical). */
extern uint32_t core_hartid(uint32_t core);

/* Broadcast mask of the OTHER started harts. Stopped harts must be left
   out: an IPI sent before their bring-up would latch until they start.
   The legacy SBI calls take a physical pointer; kernel stacks are
   identity-mapped RAM, so V2P of the on-stack mask is valid for M-mode. */
static unsigned long other_harts_mask(void) {
    unsigned long mask = 0;
    uint32_t self = get_core_id();
    /* A secondary still in bring-up only activates its own kernel VM;
       skip the broadcast. The boot core runs the core-start loop with
       sstatus.SIE = 0, so it would never ack a fence IPI and OpenSBI's
       synchronous remote fence would stall the sender until timeout. */
    if(self != 0 && !_cpu_cores[self].actived)
        return 0;
    for(uint32_t i = 0; i < _sys_info.cores && i < MAX_CORE_NUM; i++) {
        if(i != self && _cpu_cores[i].actived)
            mask |= 1UL << core_hartid(i);
    }
    return mask;
}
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
    /* exec can replace instructions without switching the current hart's page table. */
    __invalidate_icache_all();
#ifdef KERNEL_SMP
    unsigned long mask = other_harts_mask();
    if(mask != 0)
        sbi_remote_fence_i((const unsigned long*)V2P((ewokos_addr_t)&mask));
#endif
}

void flush_tlb_local(void) {
    /* Local sfence.vma only: the remote SBI broadcast would wait for harts
     * parked in the RCU expedited rendezvous with interrupts disabled. */
    __flush_tlb();
}

void flush_tlb(void) {
    /* Page-table MODIFICATION path (map/unmap/COW/permission change). Other
       harts may run a thread of the same space or cache the global kernel
       half, so the stale entries must be dropped everywhere: local sfence.vma
       + one remote sfence.vma broadcast. No D-cache sweep (riscv walks coherent
       memory; __flush_dcache_all is only fence.i) and no I-cache drop here -
       code publication does its own dcache_clean_code_range + invalidate_icache_all
       (proc_load_image / the svc cache-flush call), so a data-page edit must not
       pay a second synchronous remote fence.i round-trip. */
    __flush_tlb();
#ifdef KERNEL_SMP
    unsigned long mask = other_harts_mask();
    if(mask != 0)
        sbi_remote_sfence_vma((const unsigned long*)V2P((ewokos_addr_t)&mask),
                0, 0);
#endif
}

void flush_tlb_nosweep(void) {
    flush_tlb();
}

void dcache_clean_code_range(const void* start, uint32_t size) {
    if(!riscv_thead_cmo)
        return;
    thead_cmo_range(start, size, ARCH_CACHE_OP_CLEAN);
}

void dcache_flush_range(const void* start, uint32_t size) {
    if(!riscv_thead_cmo)
        return;
    thead_cmo_range(start, size, ARCH_CACHE_OP_CLEAN_INVAL);
}

int arch_cache_op(const void* start, uint32_t size, uint32_t op) {
    if(!riscv_thead_cmo)
        return -1;
    if(op > ARCH_CACHE_OP_CLEAN_INVAL)
        return -1;
    thead_cmo_range(start, size, op);
    return 0;
}

void flush_tlb_addr(ewokos_addr_t addr) {
    __asm__ volatile("sfence.vma %0" :: "r"(addr) : "memory");
#ifdef KERNEL_SMP
    unsigned long mask = other_harts_mask();
    if(mask != 0)
        sbi_remote_sfence_vma((const unsigned long*)V2P((ewokos_addr_t)&mask),
                addr, PAGE_SIZE);
#endif
}

void set_translation_table_base(ewokos_addr_t tlb_base) {
    /* Address-space SWITCH, not a page-table edit: __set_translation_table_base
       writes satp and issues the local sfence.vma (all spaces share ASID
       0xFFFF here, so the local flush drops the outgoing space's entries).
       The other harts keep running their own spaces and cache nothing of this
       one, so a switch needs NO remote fence. Broadcasting sbi_remote_fence_i
       + sbi_remote_sfence_vma on every proc_switch made SMP far slower than UP:
       each is a synchronous M-mode IPI round-trip to every other hart, and the
       IPC-heavy GUI workload switches thousands of times a second. Remote
       invalidation belongs only to the table-MODIFICATION paths below. */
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
    __asm__("WFI");
}
