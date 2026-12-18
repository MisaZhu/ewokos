#include <csr.h>

/* __core_id is provided by the BSP (bsp/core.c): it derives the logical
   core from the per-hart kernel stack the caller is running on. */

#define ENTRY(symbol)                    \
        .globl  symbol;                  \
        .type   symbol, function;        \
symbol:
#define ENDPROC(x)

.global __flush_dcache_all
__flush_dcache_all:
	fence.i
	ret

.global __flush_tlb
__flush_tlb:
	sfence.vma
	ret

.global __invalidate_icache_all
__invalidate_icache_all:
	fence.i
	ret

.global __set_translation_table_base
__set_translation_table_base:
	fence.i
	lui a5,0x8ffff
	slli    a5,a5,0x20
	srli    a0,a0,0xc
	or  a0,a0,a5
	csrw    satp,a0
	sfence.vma
	ret

.global __irq_enable
__irq_enable:
	csrsi   sstatus,2
	ret 

.global __irq_disable
__irq_disable:
	csrci	sstatus,2
	ret

.global __set_vector_table
__set_vector_table:
	csrw stvec, a0
	ret

.global __int_off
__int_off:
	csrrci a0, sstatus, 2
	andi a0, a0, 2
	ret

.global __int_on
__int_on:
	andi a0, a0, 2
	beqz a0, 1f
	csrsi sstatus, 2
	ret
1:
	csrci sstatus, 2
	ret

/* Ticket-free test-and-set spinlock: amoswap.w.aq acquires, the release
   store publishes the unlock to the other harts. On the contended path spin
   on a PLAIN load (not an atomic RMW every iteration) with the Zihintpause
   hint: under QEMU multi-threaded TCG a bare amoswap spin loop hogs the host
   slice of every contending vCPU and starves the lock holder, collapsing SMP
   throughput unpredictably. pause (0x0100000F) yields the slice; it decodes
   as a harmless fence nop on harts without Zihintpause. */
.global __smp_lock
__smp_lock:
	li t0, 1
1:	amoswap.w.aq t1, t0, (a0)
	beqz t1, 3f
2:	.4byte 0x0100000F	/* pause */
	lw t1, 0(a0)
	bnez t1, 2b
	j 1b
3:	ret

.global __smp_unlock
__smp_unlock:
	amoswap.w.rl zero, zero, (a0)
	ret

#ifdef KERNEL_SMP
/*
 * void arch_ap_stack_handoff(uint32_t cid, void (*cont)(uint32_t)) - noreturn.
 * Strong override of the weak default in kernel.c: switch this AP from the
 * shared static _ap_boot_stack to its runtime per-core SVC stack (published
 * by the boot core in _core_svc_stacks) and tail-call cont(cid).  Called only
 * with the full kernel VM active, so the kmalloc'd stack is mapped.  a0/a1
 * are the RISC-V argument registers; jr keeps a0 = cid for cont.
 */
.global arch_ap_stack_handoff
arch_ap_stack_handoff:
	lla     t0, _core_svc_stacks
	slli    t1, a0, 3
	add     t0, t0, t1
	ld      sp, 0(t0)
	jr      a1
#endif
