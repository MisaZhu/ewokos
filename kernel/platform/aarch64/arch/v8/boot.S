.align 3
.extern _kernel_entry_c
.section ".init"
.align 4
.global __entry
__entry:
#ifdef QCOM8GEN3_BOARD
    /* PSCI starts every QCOM8GEN3 core at this entry point.  Remember the core id
     * before any C call so secondaries can avoid touching boot-global state. */
    mrs x20, mpidr_el1
    ubfx x21, x20, #8, #8
    and x20, x20, #0xff
    orr x20, x20, x21
#endif
    # Mask exceptions and interrupts
    msr DAIFSet, #0xf

#ifdef ORIN_BOARD
    /* Resolve the logical core id while still executing in the physical
     * .init alias (MMU off).  The resolver encodes the Orin MPIDRs as
     * immediates, so it needs no mapped data.  x20 survives the C calls
     * below (callee-saved). */
    bl orin_resolve_core_id
    mov x20, x0
#endif

#ifdef MTT_E300_BOARD
    /* U-Boot `booti` hands over x0 = physical DTB address.  Save it while
     * executing at the physical .init alias (MMU off) and resolve the
     * logical core id before any C call: M1000 clusters need Aff2, which the
     * generic Aff0|Aff1 merge below drops.  x20 survives the C calls. */
    adrp x9, mtt_e300_boot_x0
    add x9, x9, :lo12:mtt_e300_boot_x0
    str x0, [x9]
    bl mtt_e300_resolve_core_id
    mov x20, x0
#endif
	
	# Check if we are running in EL2 and switch to EL1
    mrs x0, CurrentEL
    cmp x0, #4
    beq __el1_entry

#if defined(ORIN_BOARD) || defined(VIRT_GICV3) || defined(MTT_E300_BOARD)
    # Enable GICv3 system-register access at EL2 before dropping to EL1.
    # ICC_SRE_EL1.SRE is RAZ/WI while ICC_SRE_EL2.SRE=0, so the kernel's EL1
    # SRE write would be silently ignored and every ICC_* access would trap.
    # Jetson UEFI (and PSCI secondaries) enter at EL2; SRE|DIB|DFB = 0xD.
    # QEMU virt (TCG) also enters at EL2 with ICC_SRE_EL2 reset to 0.
    mov x0, #0xD
    msr S3_4_C12_C9_5, x0   /* ICC_SRE_EL2 */
    isb
#endif

#if defined(ORIN_BOARD) || defined(MTT_E300_BOARD)
    # Zero the virtual-counter offset so CNTVCT == CNTPCT (the physical system
    # counter).  On Orin the SBSA watchdog compares WCV against the physical
    # counter; M1000 U-Boot may also leave CNTVOFF_EL2 non-zero.
    mov x0, #0
    msr CNTVOFF_EL2, x0
    isb
#endif

    # Enable AARCH64 mode in EL1; Disable general exceptions trap
    mov x0, #1
    mov x1, xzr
    bfi x1, x0, #31, #1
    orr x1, x1, #0x2
    msr HCR_EL2, x1

    # Switch to EL1
    mov x0, #0x3c5
    msr SPSR_EL2, x0
    adr x2, __el1_entry 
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
	adr x0, #_svc_start_stack
    mov sp, x0

#ifdef QCOM8GEN3_BOARD
    cbnz x20, 8f

    /* UEFI's serial driver is stopped at EBS: re-enable QUP2/SE1,
     * re-init the GENI UART before any C code leaves the physical .init
     * mapping. */
    bl qcom8gen3_early_watchdog_disable
    bl qcom8gen3_early_uart_init
8:
#endif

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

#if defined(QCOM8GEN3_BOARD) || defined(ORIN_BOARD) || defined(MTT_E300_BOARD)
    cbnz x20, 8f
#endif
	bl _boot_start
#if defined(QCOM8GEN3_BOARD) || defined(ORIN_BOARD) || defined(MTT_E300_BOARD)
    b 9f
8:
    /* The boot core has already published and flushed these tables before
     * issuing PSCI CPU_ON.  APs only install them and the exception vectors. */
    bl _boot_start_secondary
9:
#endif

#ifdef KERNEL_SMP
#if defined(ORIN_BOARD) || defined(MTT_E300_BOARD)
	# logical id resolved at entry (the Aff0|Aff1 merge collides on the
	# Orin Nano 4+2 / M1000 cluster layouts)
	mov x0, x20
#else
	# core id: Aff0 on A53/A72 (virt/pi4), Aff1 on DynamIQ A76 (pi5);
	# the unused level reads as 0, so merging both yields the core number
	mrs x0, mpidr_el1
	ubfx x1, x0, #8, #8
    and x0, x0, #0xFF
	orr x0, x0, x1
#endif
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
	mov x0, #0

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
                     (0x2ul << 32) | /* IPS= 32 bit ... 000 = 32bit, 001 = 36bit, 010 = 40bit */\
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

    ldr x0, =TCREL1VAL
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
