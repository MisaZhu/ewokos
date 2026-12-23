#ifndef MMU_DEF_H
#define MMU_DEF_H

#include <stdint.h>

#define KB 1024
#define MB (1024 * KB)
#define GB (1024 * MB)

#define PAGE_SIZE       (4 * KB)
#define PAGE_TABLE_SIZE (4 * KB)

#define PAGE_DIR_NUM  512
#define PAGE_DIR_SIZE (PAGE_DIR_NUM * sizeof(uint64_t))

#define KERNEL_BASE           0x80000000
#define INTERRUPT_VECTOR_BASE 0x805DFF0000ULL

/* Direct-map ceiling above KERNEL_BASE. MMIO_BASE = KERNEL_BASE + this and
   MMIO_END = MMIO_BASE + 128MB; the relocated x86 fixed windows (fb/VGA/
   AHCI/ramdisk/NVMe/IOAPIC) live in PML4[1] at 512GB+, well clear of both.
   At 64GB the direct map ends 1MB below MMIO_BASE (P2V(64GB) =
   MMIO_BASE - phy_offset), and the fixed windows stay independent.

   The ULL is load-bearing: GB is an int, so a plain "64 * GB" overflows
   32-bit arithmetic and wraps to 0, which puts MMIO_BASE on KERNEL_BASE and
   lets the mmio mapping overwrite the kernel image's own PTEs. */
#define MAX_USABLE_MEM_SIZE (64ULL * GB)

#define AP_RW_D  0x1
#define AP_RW_R  0x2
#define AP_RW_RW 0x3

#endif
