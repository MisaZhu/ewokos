#ifndef KMALLOC_H
#define KMALLOC_H

/* kmalloc/kfree manage the kernel heap: a small identity-mapped bootstrap
   carve-out [KMALLOC_BOOT_BASE, KMALLOC_BOOT_END) for early boot, plus a
   dynamic main window [KMALLOC_BASE, KMALLOC_END) (pure VA cap, max 512MB)
   whose pages are claimed from / returned to general RAM on demand - the
   same philosophy as the dma/shm ranges, NOT a physical reservation. */

#include <stdint.h>
#include <mm/mmu.h>

void* kmalloc(uint32_t size);
void* kcalloc(uint32_t nmemb, uint32_t size);
void  kfree(void* p);
void  kmalloc_init(void);
uint32_t  kmalloc_free_size(void);

/* switch kmalloc to the page-backed main window (after kalloc_arch) */
void  kmalloc_page_mode_enable(void);
/* current backed tail of the main window (== KMALLOC_BASE when empty) */
ewokos_addr_t kmalloc_backed_end(void);

void* kmalloc_extra(page_dir_entry_t *vm, uint32_t size);
void  kfree_extra(page_dir_entry_t *vm, void* p);

#endif
