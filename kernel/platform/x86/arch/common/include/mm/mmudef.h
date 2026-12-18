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

/* 512MB left only ~255MB allocable once the 256MB ramdisk was carved out
   (ps: "memory: total 255 MB, used 223 MB, free 32 MB"), which is what made
   app launches fail on the Strix Halo board - graph_new_shm() and plain exec
   both ran out of RAM, not out of shm window or contiguous range.

   MMIO_BASE = KERNEL_BASE + this, MMIO_END = MMIO_BASE + 128MB, and the
   hardcoded x86 windows (X86_FB_VA 0xB8000000, X86_PCI_MMIO_VA 0xC0000000,
   X86_RAMDISK_VA_BASE 0xC4000000, X86_NVME_VA 0xE0000000, X86_IOAPIC_VA
   0xE0200000) start at 0xB8000000, so anything above 768MB puts those windows
   inside the identity-mapped usable range. Verified in QEMU on the UEFI-stub
   path: 640MB reaches login with zero aborts, 16GB prints the boot line with
   "mem 18432MB" and then hangs silently before login. The board boots through
   GRUB multiboot2, a different early page-table path, so the 16GB result there
   is untested. Reaching 16GB for real needs those windows moved above the new
   MMIO_END plus a wider early identity map.

   The ULL is load-bearing: GB is an int, so a plain "16 * GB" overflows 32-bit
   arithmetic and wraps to 0, which puts MMIO_BASE on KERNEL_BASE and lets the
   mmio mapping overwrite the kernel image's own PTEs. */
#define MAX_USABLE_MEM_SIZE (16ULL * GB)

#define AP_RW_D  0x1
#define AP_RW_R  0x2
#define AP_RW_RW 0x3

#endif
