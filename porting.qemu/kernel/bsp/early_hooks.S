/*
 * QEMU virt aarch64 boot hook: enable GICv3 system-register access before
 * dropping from EL2 to EL1 (TCG enters at EL2 with ICC_SRE_EL2 reset to 0).
 */
    .section ".init"
    .align 3
    .global arch_el2_boot_init
    .type arch_el2_boot_init, %function
arch_el2_boot_init:
    mov x0, #0xD
    msr S3_4_C12_C9_5, x0        /* ICC_SRE_EL2: SRE|DIB|DFB */
    isb
    ret
    .size arch_el2_boot_init, . - arch_el2_boot_init

/*
 * Logical core id decode: QEMU virt (GICv3) packs MPIDR with 16 cores per
 * Aff1 (Aff1 = idx/16, Aff0 = idx%16, see bsp/virt_mpidr.h), so the weak
 * Aff0|Aff1 merge in the common arch code collides past core 15.
 * id = Aff1*16 + Aff0. Entry hook runs in the physical .init alias with
 * MMU off; the post-boot arch_core_id hook lives in normal .text.
 */
    .section ".init"
    .align 3
    .global arch_boot_entry
    .type arch_boot_entry, %function
arch_boot_entry:
    mrs x0, mpidr_el1
    ubfx x1, x0, #8, #8        /* Aff1 */
    and x0, x0, #0xFF          /* Aff0 */
    add x0, x0, x1, lsl #4     /* Aff1*16 + Aff0 */
    ret
    .size arch_boot_entry, . - arch_boot_entry

    .section ".text"
    .align 3
    .global arch_core_id
    .type arch_core_id, %function
arch_core_id:
    mrs x0, mpidr_el1
    ubfx x1, x0, #8, #8
    and x0, x0, #0xFF
    add x0, x0, x1, lsl #4
    ret
    .size arch_core_id, . - arch_core_id
