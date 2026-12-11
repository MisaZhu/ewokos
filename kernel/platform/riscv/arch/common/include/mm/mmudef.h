#ifndef MMU_DEF_H
#define MMU_DEF_H

#include <stdint.h>

#define KB 1024
#define MB (1024*KB)
#define GB (1024*MB)

#define PAGE_SIZE (4*KB)
#define PAGE_TABLE_SIZE PAGE_SIZE

#define PAGE_DIR_NUM 512
#define PAGE_DIR_SIZE PAGE_SIZE

#ifndef KERNEL_BASE
#define KERNEL_BASE                    0x80000000 //=2G virtual address start base.
#endif
#define INTERRUPT_VECTOR_BASE          0xffff0000

/* The kmalloc main window (up to 512MB) sits above the allocable direct map
   and below MMIO_BASE, so the kernel half must leave VA room for it: cap
   usable RAM at 1GB (virt.riscv runs well below that). */
#ifndef MAX_USABLE_MEM_SIZE
#define MAX_USABLE_MEM_SIZE                   (1*GB) //max usable memory for 32bits OS
#endif


/* descriptor types */
#define SMALL_PAGE_TYPE 2
#define PAGE_DIR_2LEVEL_TYPE 1

/* access permissions */
#define AP_RW_D  0x1
#define AP_RW_R  0x2
#define AP_RW_RW 0x3

#endif
