.intel_syntax noprefix
.section .multiboot
.align 4
/* multiboot v1 header (QEMU -kernel legacy path): align + meminfo only. */
.long 0x1BADB002
.long 0x00000003
.long -(0x1BADB002 + 0x00000003)

/* multiboot2 header (GRUB multiboot2): request module/mmap/framebuffer/ACPI
 * so we get the initrd, memory map, a linear fb and the RSDP (-> MADT). */
.section .multiboot2
.align 8
mb2_start:
.long 0xE85250D6                 /* magic */
.long 0                          /* architecture: i386 */
.long mb2_end - mb2_start        /* header length */
.long -(0xE85250D6 + 0 + (mb2_end - mb2_start))
/* information request tag */
.align 8
.short 1                         /* type = information request */
.short 0                         /* flags */
.long 8 + 4 * 6                  /* size */
.long 3                          /* module */
.long 6                          /* memory map */
.long 8                          /* framebuffer */
.long 4                          /* basic meminfo */
.long 14                         /* ACPI old RSDP */
.long 15                         /* ACPI new RSDP */
/* end tag */
.align 8
.short 0
.short 0
.long 8
mb2_end:

.section .init.data,"aw"
.align 4096
.global boot_pml4
boot_pml4:
    .quad boot_pdpt + 0x003
    /* PML4[1] holds the fixed kernel windows (fb/VGA/AHCI/ramdisk/NVMe/
     * IOAPIC/IDT), relocated above the 16GB direct map. */
    .quad boot_pdpt_hi + 0x003
    .fill 510, 8, 0

.align 4096
.global boot_pdpt
boot_pdpt:
    /* Identity 0-2GB and 4-8GB via 1GB pages so GRUB multiboot2 info/module
     * placed high on big-RAM machines is readable early. PDPT[2] stays the
     * kernel high map (0x80000000->0x100000), PDPT[3] the MMIO spare window;
     * the 2-4GB identity hole is covered by a temporary spare mapping in
     * x86_multiboot2_setup when needed. */
    .quad 0x0000000000000083
    .quad 0x0000000040000083
    .quad boot_pd_high + 0x003
    .quad boot_pd_spare + 0x003
    .quad 0x0000000100000083
    .quad 0x0000000140000083
    .quad 0x0000000180000083
    .quad 0x00000001c0000083
    .fill 504, 8, 0

.align 4096
boot_pd:
    .set page, 0
    .rept 512
        .quad page + 0x083
        .set page, page + 0x200000
    .endr

.align 4096
boot_pd_high:
    .quad boot_pt_high0 + 0x003      /* 0x80000000: kernel image, 4KB pages */
    /* The early page-table pool (KERNEL_PAGE_DIR_SIZE) starts at _kernel_end
     * and is written by kalloc_append() in init_kernel_vm() while still on
     * boot_pml4, so it has to be mapped here. It cannot use 2MB pages: the
     * boot map is offset by phy_offset (V2P(V) = V - 0x7FF00000), which puts
     * 0x80200000 at physical 0x300000 - not 2MB aligned, so a large page there
     * sets reserved bits in the PD entry and faults with e=0x000a. */
    .quad boot_pt_high1 + 0x003
    .quad boot_pt_high2 + 0x003
    .fill 509, 8, 0

/* VA 0xC0000000 区备用 PD: 内核启动早期由 hw_info_arch 填入
 * 2MB 页, 映射 PCI MMIO(如 q35 的 AHCI ABAR), 内核页表(arch_vm)
 * 对同一 VA 做同样映射, 保证重映射前后地址不变 */
.align 4096
.global boot_pd_spare
boot_pd_spare:
    .fill 512, 8, 0

.align 4096
.global boot_pdpt_hi
boot_pdpt_hi:
    .quad boot_pd_spare_hi + 0x003
    .fill 511, 8, 0

/* PML4[1]'s own spare PD. boot_pd_spare stays exclusively on PDPT[3],
 * which mb2_window()/mb2_unwindow() use as a temporary 1GB window. */
.align 4096
.global boot_pd_spare_hi
boot_pd_spare_hi:
    .fill 512, 8, 0

.align 4096
boot_pt_high0:
    .set page, 0x00100000
    .rept 512
        .quad page + 0x003
        .set page, page + 0x1000
    .endr

.align 4096
boot_pt_high1:                       /* VA 0x80200000 -> PA 0x300000 */
    .set page, 0x00300000
    .rept 512
        .quad page + 0x003
        .set page, page + 0x1000
    .endr

.align 4096
boot_pt_high2:                       /* VA 0x80400000 -> PA 0x500000 */
    .set page, 0x00500000
    .rept 512
        .quad page + 0x003
        .set page, page + 0x1000
    .endr

.align 16
gdt32:
    .quad 0x0000000000000000
    .quad 0x00af9a000000ffff
    .quad 0x00cf92000000ffff
gdt32_ptr:
    .word (3 * 8) - 1
    .quad gdt32

.section .init
.code32
.extern _boot_start
.extern _kernel_entry_c
.extern x86_runtime_init
.extern x86_multiboot_setup
.extern x86_multiboot2_setup
.extern _svc_start_stack
.extern _svc_stack
.extern _bss_start
.extern _bss_end

.global __entry
__entry:
    cli
    cld
    /* GRUB multiboot: eax=0x2BADB002, ebx=phys multiboot info. BIOS-CD path
     * passes edi=bootinfo phys. Stash whichever applies; hw_info self-probes
     * when neither is present. */
    cmp eax, 0x36d76289
    je .Lmb2
    cmp eax, 0x2BADB002
    je .Lmb1
    /* rdi = bootinfo 物理地址 (BIOS-CD no-emulation 路径; BIOS 硬盘路径
     * 传 0)。hw_info 按魔数校验, 垃圾/0 均安全回退到自探测 */
    mov dword ptr [x86_uefi_bootinfo], edi
    mov dword ptr [x86_multiboot_info], 0
    mov dword ptr [x86_multiboot2_info], 0
    jmp .Lentry_stashed
.Lmb1:
    mov dword ptr [x86_uefi_bootinfo], 0
    mov dword ptr [x86_multiboot_info], ebx
    mov dword ptr [x86_multiboot2_info], 0
    jmp .Lentry_stashed
.Lmb2:
    mov dword ptr [x86_uefi_bootinfo], 0
    mov dword ptr [x86_multiboot_info], 0
    mov dword ptr [x86_multiboot2_info], ebx
.Lentry_stashed:
    mov esp, offset _svc_start_stack
    lgdt [gdt32_ptr]

    mov eax, cr4
    or eax, 1 << 5
    mov cr4, eax

    mov ecx, 0xC0000080
    rdmsr
    or eax, 1 << 8
    wrmsr

    mov eax, offset boot_pml4
    mov cr3, eax

    mov eax, cr0
    or eax, 0x80000001
    mov cr0, eax
    jmp 0x08:long_mode_entry

.code64
long_mode_entry:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax
    /* Absolute, not rip-relative: this code sits at physical 0x100000 while the
     * kernel lives at 0x80000000, so a PC32 reference to _bss_end/_svc_stack
     * only reaches ~88KB past them before the linker reports a truncated
     * relocation. */
    movabs rsp, OFFSET _svc_start_stack
    xor ebp, ebp

    movabs rdi, OFFSET _bss_start
    movabs rcx, OFFSET _bss_end
    sub rcx, rdi
    xor eax, eax
    shr rcx, 3
    rep stosq

    /* Relocate/parse multiboot info+initrd BEFORE runtime init: early boot
     * allocations (kmalloc boot) would otherwise overwrite a low initrd. */
    call x86_multiboot_setup
    call x86_multiboot2_setup
    call x86_runtime_init
    call _boot_start
    movabs rsp, OFFSET _svc_stack
    call _kernel_entry_c

halt_forever:
    cli
    hlt
    jmp halt_forever

/* ------------------------------------------------------------------
 * UEFI 入口 (boot/uefi stub 在 ExitBootServices 后进入)
 * 此时: 长模式 + 固件页表(全恒等映射), rdi = bootinfo 物理地址,
 *       段寄存器/栈仍是固件的(栈可能在 >1GB 处, 切 CR3 后不可见)。
 * 因此必须先切内核栈/段(恒等映射区内), 再切 boot_pml4 —— 与 BIOS
 * 路径的 long_mode_entry 完全同一套早期页表(恒等 0-1GB +
 * 0x80000000 -> PA 0x100000 的 2MB 高映射), 之后行为与 BIOS 一致。
 * 布局约定(boot/uefi stub 依赖): uefi_header 首个 .quad 为
 * boot_pml4 地址, uefi_entry 位于其 +8 处。
 * ------------------------------------------------------------------ */
.section .uefi,"ax"
.p2align 4
.global uefi_header
uefi_header:
    .quad boot_pml4
.global uefi_entry
uefi_entry:
    cli
    cld
    /* 暂存 bootinfo 指针, 供 hw_info_arch 消费 */
    mov qword ptr [rip + x86_uefi_bootinfo], rdi

    /* 固件栈随 CR3 切换失效, 先换到内核 init 栈(恒等映射区) */
    movabs rsp, OFFSET _svc_start_stack
    lgdt [rip + gdt32_ptr]
    lea rax, [rip + uefi_reload_cs]
    push 0x08
    push rax
    retfq
uefi_reload_cs:
    mov ax, 0x10
    mov ds, ax
    mov es, ax
    mov ss, ax
    xor eax, eax
    mov fs, ax
    mov gs, ax

    /* 切到内核早期页表(与 BIOS 路径相同), 此后调用高半区代码 */
    mov rax, offset boot_pml4
    mov cr3, rax

    movabs rdi, OFFSET _bss_start
    movabs rcx, OFFSET _bss_end
    sub rcx, rdi
    xor eax, eax
    shr rcx, 3
    rep stosq

    call x86_runtime_init
    call _boot_start
    movabs rsp, OFFSET _svc_stack
    call _kernel_entry_c

uefi_halt:
    cli
    hlt
    jmp uefi_halt

.section .init.data
.global x86_uefi_bootinfo
x86_uefi_bootinfo:
    .quad 0
.global x86_multiboot_info
x86_multiboot_info:
    .quad 0
.global x86_multiboot2_info
x86_multiboot2_info:
    .quad 0
