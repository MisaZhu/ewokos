.align 3
.extern _kernel_entry_c
.section ".init"
.align 4
.global __entry
__entry:
    # Mask exceptions and interrupts
    msr DAIFSet, #0xf

    /* Platform early-entry hook: runs in the physical .init alias with MMU
     * off.  It may preserve bootloader arguments and returns the logical
     * core id in x0; the weak default below decodes Aff0|Aff1, and BSPs
     * that need cluster-affinity decoding override it in .init.  x20 is
     * callee-saved and survives the calls below. */
    bl arch_boot_entry
    mov x20, x0
    msr tpidr_el1, x20

	# Check if we are running in EL2 and switch to EL1
    mrs x0, CurrentEL
    cmp x0, #4
    beq __el1_entry

    /* Platform EL2-before-EL1 hook (weak default: no-op).  BSPs use this to
     * enable ICC_SRE_EL2 when entering at EL2 and to zero CNTVOFF_EL2. */
    bl arch_el2_boot_init

    # Enable AARCH64 mode in EL1; Disable general exceptions trap
    mov x0, #1
    mov x1, xzr
    bfi x1, x0, #31, #1
    orr x1, x1, #0x2
    msr HCR_EL2, x1
    isb

    # Switch to EL1
    mov x0, #0x3c5
    msr SPSR_EL2, x0
    adrp x2, __el1_entry
    add x2, x2, :lo12:__el1_entry
    msr ELR_EL2, x2
    eret
	nop

.align 4
__el1_entry:	
	/* Disable Alignment check */
	mrs     x0, sctlr_el1
	bic     x0, x0, #(3 << 3)
	bic     x0, x0, #(1 << 1)
	orr     x0, x0, #(1 << 29)	/* UCI: let EL0 run DC CIVAC/CVAC/IVAC so
					   drivers can keep DMA buffers cacheable */
	msr     sctlr_el1, x0

    # Disable the MMU
    mrs x0, SCTLR_EL1
    mov x1, #1
    bic x0, x0, x1
    msr SCTLR_EL1, x0

    # Enable floating point & SIMD
    mrs x0, CPACR_EL1
    mov x1, #0x3
    bfi x0, x1, #20, #2
    msr CPACR_EL1, x0

	# Enable SMP
	mrs x0, ACTLR_EL1
	orr x0, x0, #0x40
	msr ACTLR_EL1, x0

    # Set the el1 stack
    msr spsel, #0x1	
	adrp x0, _svc_start_stack
	add x0, x0, :lo12:_svc_start_stack
    mov sp, x0

    cbnz x20, 7f
    /* Primary-core hook for early MMIO/UART setup before any C code leaves
     * the physical .init mapping (weak default: no-op). */
    bl arch_boot_primary_pre_mmu
7:

	# Create a the first frame record, this should be 0
    mov fp, xzr
    mov lr, xzr
    stp fp, lr, [sp, #-16]!
    mov fp, sp

    # Flush and invalidate the dcache and icache and TLB
    #bl arch_dcache_flush_all
    ic ialluis
    dsb sy
    isb sy
    tlbi vmalle1is
    dsb sy
    isb sy

    # Enable the icache, dcache
    mrs x0, SCTLR_EL1
    mov x1, #0x1004
    orr x0, x0, x1
    msr SCTLR_EL1, x0

    cbnz x20, 8f
	bl _boot_start
    b 9f
8:
    /* The boot core has already published and flushed these tables before
     * issuing PSCI CPU_ON.  APs only install them and the exception vectors.
     * BSPs without a dedicated secondary bootstrap use the weak fallback
     * below, which routes to _boot_start. */
    bl _boot_start_secondary
9:

#ifdef KERNEL_SMP
	# logical id resolved at entry
	mov x0, x20
    cmp x0, #0
    bne slave_core
#endif

	msr spsel, #0x1	
	ldr x0, =_svc_stack
	mov sp, x0

	ldr x1, =_kernel_entry_c
	br x1 
	b _halt

#ifdef KERNEL_SMP
slave_core:      
	# All APs enter on ONE shared static 16K stack (_ap_boot_stack): the
	# boot core releases them one at a time (actived wait) and each hands
	# off to its runtime per-core stack in _slave_kernel_entry_c before
	# actived is published, so the shared slot never overlaps.
	ldr x0, =_ap_boot_stack
	msr spsel, #0x1
	mov sp, x0
	mov x0, x20

    ldr x1, =_slave_kernel_entry_c 
    br x1
	b	halt
#endif

#define  MAIR1VAL ((0x00ul << (0 * 8)) |\
                   (0x04ul << (1 * 8)) |\
                   (0x44ul << (2 * 8)) |\
                   (0xfful << (3 * 8)) )

#ifdef PAGE_SIZE_64K
 #define TCR_TG1_VAL  (0x3ul << 30) /* TG1=64KB */
 #define TCR_TG0_VAL  (0x1ul << 14) /* TG0=64KB */
 #define TCR_T1SZ_VAL (22ul  << 16) /* 42-bit VA space */
 #define TCR_T0SZ_VAL (22ul  << 0)  /* 42-bit VA space */
#elif defined(PAGE_SIZE_16K)
 #define TCR_TG1_VAL  (0x1ul << 30) /* TG1=16KB */
 #define TCR_TG0_VAL  (0x2ul << 14) /* TG0=16KB */
 #define TCR_T1SZ_VAL (17ul  << 16) /* 47-bit VA space */
 #define TCR_T0SZ_VAL (17ul  << 0)  /* 47-bit VA space */
#else
 #define TCR_TG1_VAL  (0x2ul << 30) /* TG1=4KB */
 #define TCR_TG0_VAL  (0x0ul << 14) /* TG0=4KB */
 #define TCR_T1SZ_VAL (0x2ul << 16) /* 2^62 size */
 #define TCR_T0SZ_VAL (25ul  << 0)  /* 512G */
#endif

 #define TCREL1VAL  ((0x0ul << 37) | /* TBI=0, no tagging */\
                     (0x1ul << 36) | /* AS=1, 16-bit ASID in TTBR0[63:48] (RES0 on 8-bit-ASID cores, see asid_bits()) */\
                     /* IPS bits [34:32] are filled at runtime from PARange */\
                     TCR_TG1_VAL   | /* options are 10=4KB, 01=16KB, 11=64KB ... take care differs from TG0 */\
                     (0x3ul << 28) | /* SH1=3 inner ... options 00 = Non-shareable, 01 = INVALID, 10 = Outer Shareable, 11 = Inner Shareable */\
                     (0x1ul << 26) | /* ORGN1=1 write back .. options 00 = Non-cacheable, 01 = Write back cacheable, 10 = Write thru cacheable, 11 = Write Back Non-cacheable */\
                     (0x1ul << 24) | /* IRGN1=1 write back .. options 00 = Non-cacheable, 01 = Write back cacheable, 10 = Write thru cacheable, 11 = Write Back Non-cacheable */\
                     (0x0ul << 23) |  /* EPD1 ... Translation table walk disable for translations using TTBR1_EL1  0 = walk, 1 = generate fault */\
                     TCR_T1SZ_VAL  | /* The region size is 2 POWER (64-T1SZ) bytes */\
                     TCR_TG0_VAL   | /* options are 00=4KB, 01=64KB, 10=16KB ... take care differs from TG1 */\
                     (0x3ul << 12) | /* SH0=3 inner ... .. options 00 = Non-shareable, 01 = INVALID, 10 = Outer Shareable, 11 = Inner Shareable */\
                     (0x1ul << 10) | /* ORGN0=1 write back .. options 00 = Non-cacheable, 01 = Write back cacheable, 10 = Write thru cacheable, 11 = Write Back Non-cacheable */\
                     (0x1ul << 8)  | /* IRGN0=1 write back .. options 00 = Non-cacheable, 01 = Write back cacheable, 10 = Write thru cacheable, 11 = Write Back Non-cacheable */\
                     (0x0ul << 7) | /* EPD0  ... Translation table walk disable for translations using TTBR0_EL1  0 = walk, 1 = generate fault */\
                     TCR_T0SZ_VAL ) /* The region size is 2 POWER (64-T0SZ) bytes */

 #define SCTLREL1VAL ((0xC00800)| /* set mandatory reserved bits */\
                      (1 << 12) | /* I, Instruction cache enable. This is an enable bit for instruction caches at EL0 and EL1 */\
                      (0 << 4)  | /* SA0, tack Alignment Check Enable for EL0 */\
                      (0 << 3)  | /* SA, Stack Alignment Check Enable */\
                      (1 << 2)  | /* C, Data cache enable. This is an enable bit for data caches at EL0 and EL1 */\
                      (0 << 1)  | /* A, Alignment check enable bit */\
                      (1 << 0))   /* set M, enable MMU */


.global load_boot_pgt
load_boot_pgt:
    ldr x1, =MAIR1VAL
	msr mair_el1, x1

    msr ttbr0_el1, x0 
	isb

    /* TCR.IPS must cover the platform's physical address width. Boards whose
     * DRAM lives above 1TiB (Apple M4: 0x10001384000..) cannot use a hardcoded
     * 40-bit IPS; derive it from ID_AA64MMFR0_EL1.PARange (clamp to 48-bit,
     * avoiding the 52-bit DS requirement). */
    ldr x0, =TCREL1VAL
    mrs x1, id_aa64mmfr0_el1
    and x1, x1, #0xf
    cmp x1, #6
    mov x2, #5
    csel x1, x1, x2, lo
    orr x0, x0, x1, lsl #32
    msr tcr_el1, x0
    isb sy
    dsb sy

    mrs x0, sctlr_el1
    ldr x1, =SCTLREL1VAL
    orr x0, x0, x1
    msr sctlr_el1, x0

    dsb sy
    isb sy
	ret

_halt:
	wfi
	b	_halt

/*
 * Weak platform boot hooks (override in a BSP object to change platform
 * behaviour without adding board macros to the common boot path).
 */
.weak arch_boot_entry
.type arch_boot_entry, %function
arch_boot_entry:
    mrs x0, mpidr_el1
    ubfx x1, x0, #8, #8
    and x0, x0, #0xff
    orr x0, x0, x1
    ret
.size arch_boot_entry, . - arch_boot_entry

.weak arch_el2_boot_init
.type arch_el2_boot_init, %function
arch_el2_boot_init:
    ret
.size arch_el2_boot_init, . - arch_el2_boot_init

.weak arch_boot_primary_pre_mmu
.type arch_boot_primary_pre_mmu, %function
arch_boot_primary_pre_mmu:
    ret
.size arch_boot_primary_pre_mmu, . - arch_boot_primary_pre_mmu

.weak _boot_start_secondary
.type _boot_start_secondary, %function
_boot_start_secondary:
    b _boot_start
.size _boot_start_secondary, . - _boot_start_secondary
