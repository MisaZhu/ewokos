#ifndef KMALLOC_VM_H
#define KMALLOC_VM_H

/* kmalloc_vm/kfree_vm manage a page-backed window
   [KMALLOC_VM_BASE, KMALLOC_VM_BASE+KMALLOC_VM_SIZE) in the user half:
   pages are claimed from general RAM (kalloc_page) and mapped into the
   given vm on demand - no physical reservation. VA blocks are tracked
   globally (so a block is never handed to two owners at once) but each
   block is mapped into exactly one vm, recorded on the block itself.
   Thread stacks are allocated from here (see thread_stack_alloc). */

#include <stdint.h>
#include <mm/mmu.h>

void  kmalloc_vm_init(void);
void* kmalloc_vm(page_dir_entry_t *vm, uint32_t size);
void  kfree_vm(page_dir_entry_t *vm, void* p);
/* fork from a thread: map a private copy of from_vm's block at `addr`
   into to_vm at the SAME VA, so the forked child can resume on the
   calling thread's stack layout. Contents are NOT copied - the caller
   clones them page by page. Returns the address, or NULL on failure. */
void* kmalloc_vm_clone(page_dir_entry_t *to_vm, page_dir_entry_t *from_vm, void* addr);
/* Drop every block still mapped into vm (used by proc_funeral before the
   page tables are freed). Free blocks are kept for reuse. */
void  kmalloc_vm_release(page_dir_entry_t *vm);

#endif