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
