/* SPDX-License-Identifier: Apache-2.0 */

/*
 * Dirty-tracked FPU + RVV 1.0 (VLEN <= 256 or <= 1024) context save/restore for RV64.
 *
 * State layout (ARCH_FPU_STATE_SIZE = 1344 bytes for VLEN<=256,
 *               or 4416 bytes with RISCV_MAX_VLEN_1024, 16-byte aligned):
 *   +0x000: uint64_t flags   (bit 0 = FP saved, bit 1 = RVV saved)
 *   +0x008: uint64_t fcsr
 *   +0x010: uint64_t f[32]   (256 bytes)
 *   +0x110: uint64_t vstart
 *   +0x118: uint64_t vcsr
 *   +0x120: uint64_t vl
 *   +0x128: uint64_t vtype
 *   +0x130: uint64_t pad[2]  (align vregs to 16 bytes -> +0x140)
 *   +0x140: uint8_t  v[32 * vlenb] (1024 B @ VLEN=256, 4096 B @ VLEN=1024)
 *
 * Fast path: integer-only processes keep sstatus.FS == INITIAL and
 * sstatus.VS == INITIAL, so arch_fpu_save/restore return after a single
 * sstatus/flags check with zero register traffic.
 */

#ifdef RISCV_FPU_RVV_CTX

#define SSTATUS_FS_MASK     0x6000
#define SSTATUS_FS_INITIAL  0x2000
#define SSTATUS_FS_CLEAN    0x4000
#define SSTATUS_FS_DIRTY    0x6000

#define SSTATUS_VS_MASK     0x0600
#define SSTATUS_VS_INITIAL  0x0200
#define SSTATUS_VS_CLEAN    0x0400
#define SSTATUS_VS_DIRTY    0x0600

    .text
    .option push
    .option arch, +f, +d, +v

.global arch_fpu_init
arch_fpu_init:
    sd      zero, 0(a0)         /* flags = 0 (neither FP nor RVV dirty) */
    sd      zero, 8(a0)         /* fcsr = 0 */
    ret

.global arch_fpu_save
arch_fpu_save:
    csrr    t0, sstatus
    li      t1, 0               /* fresh flags (ctx->fpu from trap frame is uninitialized) */

    /* Save FP registers whenever sstatus.FS is CLEAN (10) or DIRTY (11).
     * OFF (00) and INITIAL (01) have bit 14 (0x4000) == 0 and take the fast path. */
    li      t2, SSTATUS_FS_CLEAN
    and     t3, t0, t2
    beqz    t3, .Lsave_check_v

    frcsr   t4
    sd      t4, 8(a0)
    fsd     f0,  0x010(a0)
    fsd     f1,  0x018(a0)
    fsd     f2,  0x020(a0)
    fsd     f3,  0x028(a0)
    fsd     f4,  0x030(a0)
    fsd     f5,  0x038(a0)
    fsd     f6,  0x040(a0)
    fsd     f7,  0x048(a0)
    fsd     f8,  0x050(a0)
    fsd     f9,  0x058(a0)
    fsd     f10, 0x060(a0)
    fsd     f11, 0x068(a0)
    fsd     f12, 0x070(a0)
    fsd     f13, 0x078(a0)
    fsd     f14, 0x080(a0)
    fsd     f15, 0x088(a0)
    fsd     f16, 0x090(a0)
    fsd     f17, 0x098(a0)
    fsd     f18, 0x0a0(a0)
    fsd     f19, 0x0a8(a0)
    fsd     f20, 0x0b0(a0)
    fsd     f21, 0x0b8(a0)
    fsd     f22, 0x0c0(a0)
    fsd     f23, 0x0c8(a0)
    fsd     f24, 0x0d0(a0)
    fsd     f25, 0x0d8(a0)
    fsd     f26, 0x0e0(a0)
    fsd     f27, 0x0e8(a0)
    fsd     f28, 0x0f0(a0)
    fsd     f29, 0x0f8(a0)
    fsd     f30, 0x100(a0)
    fsd     f31, 0x108(a0)
    ori     t1, t1, 1

.Lsave_check_v:
    /* Save RVV 1.0 state whenever sstatus.VS is CLEAN (10) or DIRTY (11).
     * OFF (00) and INITIAL (01) have bit 10 (0x0400) == 0 and take the fast path. */
    li      t2, SSTATUS_VS_CLEAN
    and     t3, t0, t2
    beqz    t3, .Lsave_done

    csrr    t4, vstart
    sd      t4, 0x110(a0)
    csrr    t4, vcsr
    sd      t4, 0x118(a0)
    csrr    t4, vl
    sd      t4, 0x120(a0)
    csrr    t4, vtype
    sd      t4, 0x128(a0)

    addi    t5, a0, 0x140
    csrr    t6, vlenb
    slli    t6, t6, 3           /* 8 * vlenb bytes per vs8r */
    csrwi   vstart, 0           /* vs8r.v skips bytes < vstart */
    vs8r.v  v0,  (t5)
    add     t5, t5, t6
    vs8r.v  v8,  (t5)
    add     t5, t5, t6
    vs8r.v  v16, (t5)
    add     t5, t5, t6
    vs8r.v  v24, (t5)
    ori     t1, t1, 2

.Lsave_done:
    sd      t1, 0(a0)
    ret

.global arch_fpu_restore
arch_fpu_restore:
    ld      t1, 0(a0)
    beqz    t1, .Lrestore_done

    /* Restore FP registers if previously saved. */
    andi    t2, t1, 1
    beqz    t2, .Lrestore_check_v

    li      t3, SSTATUS_FS_INITIAL
    csrs    sstatus, t3
    ld      t4, 8(a0)
    fscsr   t4
    fld     f0,  0x010(a0)
    fld     f1,  0x018(a0)
    fld     f2,  0x020(a0)
    fld     f3,  0x028(a0)
    fld     f4,  0x030(a0)
    fld     f5,  0x038(a0)
    fld     f6,  0x040(a0)
    fld     f7,  0x048(a0)
    fld     f8,  0x050(a0)
    fld     f9,  0x058(a0)
    fld     f10, 0x060(a0)
    fld     f11, 0x068(a0)
    fld     f12, 0x070(a0)
    fld     f13, 0x078(a0)
    fld     f14, 0x080(a0)
    fld     f15, 0x088(a0)
    fld     f16, 0x090(a0)
    fld     f17, 0x098(a0)
    fld     f18, 0x0a0(a0)
    fld     f19, 0x0a8(a0)
    fld     f20, 0x0b0(a0)
    fld     f21, 0x0b8(a0)
    fld     f22, 0x0c0(a0)
    fld     f23, 0x0c8(a0)
    fld     f24, 0x0d0(a0)
    fld     f25, 0x0d8(a0)
    fld     f26, 0x0e0(a0)
    fld     f27, 0x0e8(a0)
    fld     f28, 0x0f0(a0)
    fld     f29, 0x0f8(a0)
    fld     f30, 0x100(a0)
    fld     f31, 0x108(a0)

.Lrestore_check_v:
    andi    t2, t1, 2
    beqz    t2, .Lrestore_done

    li      t3, SSTATUS_VS_INITIAL
    csrs    sstatus, t3

    addi    t5, a0, 0x140
    csrr    t6, vlenb
    slli    t6, t6, 3           /* 8 * vlenb bytes per vl8r */
    csrwi   vstart, 0           /* vl8r.v skips bytes < vstart */
    vl8r.v  v0,  (t5)
    add     t5, t5, t6
    vl8r.v  v8,  (t5)
    add     t5, t5, t6
    vl8r.v  v16, (t5)
    add     t5, t5, t6
    vl8r.v  v24, (t5)

    ld      t3, 0x120(a0)       /* vl */
    ld      t4, 0x128(a0)       /* vtype */
    vsetvl  zero, t3, t4
    ld      t4, 0x118(a0)       /* vcsr */
    csrw    vcsr, t4
    ld      t4, 0x110(a0)       /* vstart */
    csrw    vstart, t4

.Lrestore_done:
    ret

    .option pop
#endif /* RISCV_FPU_RVV_CTX */
