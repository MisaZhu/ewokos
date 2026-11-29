#ifndef KMALLOC_VM_H
#define KMALLOC_VM_H

/* kmalloc_vm/kfree_vm manage a per-process page-backed window
   [KMALLOC_VM_BASE, KMALLOC_VM_BASE+KMALLOC_VM_SIZE) in the user half:
   pages are claimed from general RAM (kalloc_page) and mapped into the
   given vm on demand - no physical reservation. */

#include <stdint.h>
#include <mm/mmu.h>

void  kmalloc_vm_init(void);
void* kmalloc_vm(page_dir_entry_t *vm, uint32_t size);
void  kfree_vm(page_dir_entry_t *vm, void* p);

#endif
