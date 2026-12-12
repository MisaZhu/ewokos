#include <arch_context.h>

    .text
    .altmacro

/*
 * Prepares to enter a system call or exception by saving all registers to the
 * stack.
 */
	.macro SAVE_ALL
    //switch to kernel irq static
    csrrw sp, sscratch, sp
#if RV64_TRAP_FRAME_SIZE <= 2047
    addi sp, sp, -RV64_TRAP_FRAME_SIZE
#elif RV64_TRAP_FRAME_SIZE <= 4096
    addi sp, sp, -2048
    addi sp, sp, -(RV64_TRAP_FRAME_SIZE - 2048)
#else
    addi sp, sp, -2048
    addi sp, sp, -2048
    addi sp, sp, -(RV64_TRAP_FRAME_SIZE - 4096)
#endif

    //save geniric register
    sd x1,   1 * 8(sp)
    sd x3,   3 * 8(sp)
    sd x4,   4 * 8(sp)
    sd x5,   5 * 8(sp)
    sd x6,   6 * 8(sp)
    sd x7,   7 * 8(sp)
    sd x8,   8 * 8(sp)
    sd x9,   9 * 8(sp)
    sd x10, 10 * 8(sp)
    sd x11, 11 * 8(sp)
    sd x12, 12 * 8(sp)
    sd x13, 13 * 8(sp)
    sd x14, 14 * 8(sp)
    sd x15, 15 * 8(sp)
    sd x16, 16 * 8(sp)
    sd x17, 17 * 8(sp)
    sd x18, 18 * 8(sp)
    sd x19, 19 * 8(sp)
    sd x20, 20 * 8(sp)
    sd x21, 21 * 8(sp)
    sd x22, 22 * 8(sp)
    sd x23, 23 * 8(sp)
    sd x24, 24 * 8(sp)
    sd x25, 25 * 8(sp)
    sd x26, 26 * 8(sp)
    sd x27, 27 * 8(sp)
    sd x28, 28 * 8(sp)
    sd x29, 29 * 8(sp)
    sd x30, 30 * 8(sp)
    sd x31, 31 * 8(sp)
    //save return pc
    csrr t0, sepc
    sd t0, 0 * 8(sp)
    //save status
    csrr t0, sstatus
    sd t0, 32 * 8(sp) 
#ifdef RV64_USER_VECTOR
    .option push
    .option arch, +d, +v
    li t1, 0x6000
    and t1, t1, t0
    beqz t1, 1f
    .irp nr,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        fsd f\nr, RV64_FP_OFFSET + 8 * \nr(sp)
    .endr
    frcsr t1
    sd t1, RV64_FCSR_OFFSET(sp)
1:
    andi t1, t0, 0x600
    beqz t1, 2f
    csrrw t1, vstart, zero
    sd t1, RV64_VSTART_OFFSET(sp)
    csrr t1, vcsr
    sd t1, RV64_VCSR_OFFSET(sp)
    csrr t1, vl
    sd t1, RV64_VL_OFFSET(sp)
    csrr t1, vtype
    sd t1, RV64_VTYPE_OFFSET(sp)
    addi t1, sp, RV64_VECTOR_OFFSET
    .irp nr,0,8,16,24
        vs8r.v v\nr, (t1)
        addi t1, t1, 8 * RV64_MAX_VLENB
    .endr
2:
    .option pop
#endif
    //save sp
    csrr t0, sscratch
    sd t0 , 2* 8(sp)
    /* The C handler records stval and scause. Clear the spare frame fields. */
    sd zero, 35 * 8(sp)
    sd zero, 36 * 8(sp)
    sd zero, 37 * 8(sp)
	.endm

/*
 * Prepares to return from a system call or exception by restoring all
 * registers from the stack.
 */
	.macro RESTORE_ALL
    //restore return pc
    ld  t0,   0 * 8(sp)
    csrw   sepc, t0 
    //restore status
    ld  t0,   32 * 8(sp) 
    csrw   sstatus, t0

#ifdef RV64_USER_VECTOR
    .option push
    .option arch, +d, +v
    li t1, 0x6000
    and t1, t1, t0
    beqz t1, 1f
    .irp nr,0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19,20,21,22,23,24,25,26,27,28,29,30,31
        fld f\nr, RV64_FP_OFFSET + 8 * \nr(sp)
    .endr
    ld t1, RV64_FCSR_OFFSET(sp)
    fscsr t1
1:
    andi t1, t0, 0x600
    beqz t1, 2f
    csrw vstart, zero
    addi t1, sp, RV64_VECTOR_OFFSET
    .irp nr,0,8,16,24
        vl8re8.v v\nr, (t1)
        addi t1, t1, 8 * RV64_MAX_VLENB
    .endr
    ld t1, RV64_VL_OFFSET(sp)
    ld t2, RV64_VTYPE_OFFSET(sp)
    vsetvl zero, t1, t2
    ld t1, RV64_VCSR_OFFSET(sp)
    csrw vcsr, t1
    ld t1, RV64_VSTART_OFFSET(sp)
    csrw vstart, t1
2:
    csrw sstatus, t0
    .option pop
#endif
    //restor user stack pointer
    ld t0, 2 * 8(sp)
    csrw    sscratch, t0

    //restore generic register
    ld x1,   1 * 8(sp)
    ld x3,   3 * 8(sp)
    ld x4,   4 * 8(sp)
    ld x5,   5 * 8(sp)
    ld x6,   6 * 8(sp)
    ld x7,   7 * 8(sp)
    ld x8,   8 * 8(sp)
    ld x9,   9 * 8(sp)
    ld x10, 10 * 8(sp)
    ld x11, 11 * 8(sp)
    ld x12, 12 * 8(sp)
    ld x13, 13 * 8(sp)
    ld x14, 14 * 8(sp)
    ld x15, 15 * 8(sp)
    ld x16, 16 * 8(sp)
    ld x17, 17 * 8(sp)
    ld x18, 18 * 8(sp)
    ld x19, 19 * 8(sp)
    ld x20, 20 * 8(sp)
    ld x21, 21 * 8(sp)
    ld x22, 22 * 8(sp)
    ld x23, 23 * 8(sp)
    ld x24, 24 * 8(sp)
    ld x25, 25 * 8(sp)
    ld x26, 26 * 8(sp)
    ld x27, 27 * 8(sp)
    ld x28, 28 * 8(sp)
    ld x29, 29 * 8(sp)
    ld x30, 30 * 8(sp)
    ld x31, 31 * 8(sp)

#if RV64_TRAP_FRAME_SIZE <= 2047
    addi sp, sp, RV64_TRAP_FRAME_SIZE
#elif RV64_TRAP_FRAME_SIZE <= 4094
    addi sp, sp, 2047
    addi sp, sp, (RV64_TRAP_FRAME_SIZE - 2047)
#else
    addi sp, sp, 2047
    addi sp, sp, 2047
    addi sp, sp, (RV64_TRAP_FRAME_SIZE - 4094)
#endif
    csrrw sp, sscratch, sp
	.endm

.global interrupt_table_start, interrupt_table_end
interrupt_table_start: /*interrupt table, with syscall and irq items*/
    j    trap_entry 
interrupt_table_end:

	/* trap entry */
	.align 2
	.global trap_entry
trap_entry:
    SAVE_ALL

	csrr a0, scause
	csrr a1, sepc
	csrr a2, stval
	mv a3, sp
    
	jal handle_trap

    RESTORE_ALL
	sret
