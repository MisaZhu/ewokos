.intel_syntax noprefix
/* Per-core ceiling shared with the C side: MAX_CORE_NUM (sysinfo.h) is the
 * single source of truth, aliased by CPU_MAX_CORES (kernel/core.h) and fed
 * to this assembler via -DMAX_CORE_NUM (make.rule). The per-core TSS / IRQ
 * stacks below must cover every core the scheduler can bind (CPU_MAX_CORES),
 * so size them from the same value rather than a private literal. */
.equ X86_RUNTIME_TSS_SIZE, 104
.equ X86_RUNTIME_IRQ_STACK_SIZE, 0x4000
.extern x86_smp_mapping_init
.extern x86_apic_id_to_core_id
.section .data
.align 16
runtime_gdt:
    .quad 0x0000000000000000
    .quad 0x00af9a000000ffff
    .quad 0x00cf92000000ffff
    .quad 0x00cff2000000ffff
    .quad 0x00affa000000ffff
    .quad 0x0000000000000000
    .quad 0x0000000000000000
runtime_gdt_ptr:
    .word (7 * 8) - 1
    .quad runtime_gdt

.align 16
runtime_tss:
    .zero X86_RUNTIME_TSS_SIZE * MAX_CORE_NUM

.section .bss
.align 16
runtime_irq_stack:
    .zero X86_RUNTIME_IRQ_STACK_SIZE * MAX_CORE_NUM

#ifdef KERNEL_SMP
.section .text
/* void arch_ap_stack_handoff(uint32_t cid, void (*cont)(uint32_t)) - noreturn.
 * rdi = cid, rsi = cont: switch this AP from the shared static _ap_boot_stack
 * to its runtime per-core SVC stack (published by the boot core) and tail-call
 * cont(cid).  Called only with the full kernel VM active. */
.global arch_ap_stack_handoff
arch_ap_stack_handoff:
    mov edi, edi                    /* cid is a uint32_t: clear rdi upper half */
    lea rax, [rip + _core_svc_stacks]
    mov rax, [rax + rdi*8]
    mov rsp, rax
    jmp rsi
#endif

.section .text

.global x86_runtime_init
x86_runtime_init:
    push rbx
    sub rsp, 8
    call x86_smp_mapping_init
    mov eax, 1
    xor ecx, ecx
    cpuid
    mov eax, ebx
    shr eax, 24
    and eax, 0xff
    mov edi, eax
    call x86_apic_id_to_core_id

    lea rdx, [rip + runtime_tss]
    mov ecx, eax
    imul rcx, X86_RUNTIME_TSS_SIZE
    add rdx, rcx

    lea rcx, [rip + runtime_irq_stack]
    imul rax, X86_RUNTIME_IRQ_STACK_SIZE
    add rcx, rax
    add rcx, X86_RUNTIME_IRQ_STACK_SIZE - 16
    mov qword ptr [rdx + 4], rcx
    mov word ptr [rdx + 102], X86_RUNTIME_TSS_SIZE

    mov rax, cr0
    and eax, 0xfffffffb
    or eax, 0x2
    mov cr0, rax
    clts

    mov rax, cr4
    or eax, 0x600
    mov cr4, rax
    fninit

    lea rax, [rip + runtime_gdt + 40]
    mov word ptr [rax + 0], X86_RUNTIME_TSS_SIZE - 1
    mov word ptr [rax + 2], dx
    shr rdx, 16
    mov byte ptr [rax + 4], dl
    mov byte ptr [rax + 5], 0x89
    mov byte ptr [rax + 6], 0x00
    shr rdx, 8
    mov byte ptr [rax + 7], dl
    shr rdx, 8
    mov dword ptr [rax + 8], edx
    mov dword ptr [rax + 12], 0

    lea rax, [rip + runtime_gdt_ptr]
    lgdt [rax]
    lea rax, [rip + 1f]
    push 0x08
    push rax
    lretq
1:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    mov ax, 0x28
    ltr ax
    add rsp, 8
    pop rbx
    ret

/*
 * Per-proc SSE/x87 context save-restore.
 *
 * The kernel is built -mno-sse and __memcpy32 is rep movsq, so nothing in the
 * kernel ever touches xmm; the only cross-context clobber is one user proc's
 * live SIMD state being overwritten by another proc that runs in between.
 * proc_switch() calls these around the GPR/tls_base hand-off (mirrors aarch64,
 * which carries fpu[] inside its context_t). x86 fxsave/fxrstor need a
 * 16-byte-aligned operand, which is why the state lives in a compiler-aligned
 * proc_t field rather than in the 8-aligned trap frame. CR4.OSFXSR/OSXMMEXCPT
 * and CR0.MP (EM/TS clear) are already enabled by x86_runtime_init above.
 *
 * arch_fpu_init seeds a clean, valid image into a zeroed buffer: fxrstor of an
 * all-zero image would set MXCSR=0, i.e. all six SSE exceptions UNMASKED, and
 * cause spurious #XF on the first SIMD fault the proc takes.
 */
.global arch_fpu_save
arch_fpu_save:
    fxsave [rdi]
    ret

.global arch_fpu_restore
arch_fpu_restore:
    fxrstor [rdi]
    ret

.global arch_fpu_init
arch_fpu_init:
    mov word ptr [rdi + 0], 0x037f     /* FCW: all x87 exceptions masked */
    mov dword ptr [rdi + 24], 0x1f80   /* MXCSR: all six SSE exceptions masked */
    mov dword ptr [rdi + 28], 0xffff   /* MXCSR_MASK */
    ret

.global __core_id
__core_id:
    push rbx
    mov eax, 1
    xor ecx, ecx
    cpuid
    mov eax, ebx
    shr eax, 24
    and eax, 0xff
    pop rbx
    ret

.global __cpu_cores
__cpu_cores:
    push rbx
    mov eax, 1
    xor ecx, ecx
    cpuid
    mov eax, ebx
    shr eax, 16
    and eax, 0xff
    test eax, eax
    jnz 1f
    mov eax, 1
1:
    pop rbx
    ret

.global __set_vector_table
__set_vector_table:
    lidt [rdi]
    ret

.global __invalidate_icache_all
__invalidate_icache_all:
    mfence
    ret

.global __flush_dcache_all
__flush_dcache_all:
    wbinvd
    ret

.global __invalidate_dcache_all
__invalidate_dcache_all:
    wbinvd
    ret

.global __flush_tlb
__flush_tlb:
    /* A bare CR3 reload flushes only non-global entries. Kernel direct-map and
     * image PTEs carry the global bit (set_pte_flags), so a stale global alias
     * to a freed-and-reused page survives CR3 reload and the cross-core
     * shootdown, letting another core's store corrupt the new owner. Clearing
     * CR4.PGE flushes global entries; restore it, then reload CR3. */
    mov rax, cr4
    mov rdx, rax
    and rax, ~0x80
    mov cr4, rax
    mov cr4, rdx
    mov rax, cr3
    mov cr3, rax
    ret

.global __set_translation_table_base
__set_translation_table_base:
    mov cr3, rdi
    ret

.global __irq_enable
__irq_enable:
    sti
    ret

.global __irq_disable
__irq_disable:
    cli
    ret

.global __int_off
__int_off:
    pushfq
    pop rax
    cli
    ret

.global __int_on
__int_on:
    push rdi
    popfq
    ret

.global __smp_lock
__smp_lock:
    mov eax, 1
1:
    xchg eax, dword ptr [rdi]
    test eax, eax
    jz 2f
    pause
    mov eax, 1
    jmp 1b
2:
    xor eax, eax
    ret

.global __smp_unlock
__smp_unlock:
    mov dword ptr [rdi], 0
    ret
