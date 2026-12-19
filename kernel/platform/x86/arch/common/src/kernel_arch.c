/*
 * x86_64 kernel arch hooks.
 *
 * Strong override of the weak no-op default in the common
 * kernel/kernel/src/kernel.c (declared in <kernel/kernel.h>). It reproduces the
 * `__x86_64__` block that used to sit at the top of _kernel_entry_c(): mask
 * interrupts before touching anything else. Keeping it here lets the common
 * kernel.c stay free of architecture #if macros.
 */
#include <kernel/kernel.h>
#include <kernel/hw_info.h>
#include <mm/mmu.h>
#include <mm/kalloc.h>
#include <kstring.h>
#include <stddef.h>

void arch_kernel_entry_early(void) {
    __asm__ volatile("cli");
}

static inline page_table_entry_t* entry_to_table_local(page_table_entry_t* entry) {
    return (page_table_entry_t*)P2V((ewokos_addr_t)(entry->Address << 12));
}

/*
 * Strong override of the weak default in the common kernel.c: give each process
 * a private user half but share the kernel high-half PDP entries. Reproduces
 * the `__x86_64__` clone_kernel_vm() that used to live inline in kernel.c.
 */
void arch_set_proc_vm(page_dir_entry_t* vm) {
    page_table_entry_t* kernel_pdpt;
    page_table_entry_t* proc_pdpt;
    page_table_entry_t* kernel_pdpt_hi;
    page_table_entry_t* proc_pdpt_hi;

    memset(vm, 0, PAGE_DIR_SIZE);
    flush_dcache();

    proc_pdpt = kalloc_page_table();
    if (proc_pdpt == NULL) {
        return;
    }
    memset(proc_pdpt, 0, PAGE_TABLE_SIZE);

    proc_pdpt_hi = kalloc_page_table();
    if (proc_pdpt_hi == NULL) {
        return;
    }
    memset(proc_pdpt_hi, 0, PAGE_TABLE_SIZE);

    vm[0].value = 0;
    vm[0].present = 1;
    vm[0].rw = 1;
    vm[0].us = 1;
    vm[0].Address = (uint64_t)V2P(proc_pdpt) >> 12;

    /* us must be set here too: x86 requires it at every level, and the
     * VGA text page plus the userspace framebuffer window under PML4[1]
     * are written from user space. The leaves stay supervisor-only. */
    vm[1].value = 0;
    vm[1].present = 1;
    vm[1].rw = 1;
    vm[1].us = 1;
    vm[1].Address = (uint64_t)V2P(proc_pdpt_hi) >> 12;

    kernel_pdpt = entry_to_table_local(&_kernel_info.kernel_vm[0]);
    /* the direct map now spans PDPT[2..] at 16GB, so share every kernel
     * high-half PDPT entry by value, not just [2] and [3]. */
    for (uint32_t i = PAGE_PDPT_INDEX(KERNEL_BASE); i < 512; i++) {
        proc_pdpt[i] = kernel_pdpt[i];
    }
    kernel_pdpt_hi = entry_to_table_local(&_kernel_info.kernel_vm[1]);
    for (uint32_t i = 0; i < 512; i++) {
        proc_pdpt_hi[i] = kernel_pdpt_hi[i];
    }

    /* No whole-range DMA identity pre-map: sys_dma_alloc() maps each buffer on
     * demand into the high DMA_V_BASE window, so the range size costs no
     * per-process page tables; the rest of the user half stays private. */
    flush_tlb();
}

/*
 * The x86 AP trampoline passes the target logical core id explicitly in the
 * first argument register. Prefer it over the APIC-id based lookup so each AP
 * binds to the correct per-core idle slot during early bring-up.
 */
uint32_t arch_slave_resolve_core(uint32_t boot_core_id, uint32_t detected_cid) {
    if (boot_core_id < _sys_info.cores) {
        return boot_core_id;
    }
    return detected_cid;
}

/*
 * kmalloc window sync is a no-op on x86: the window (capped below
 * KMALLOC_VA_LIMIT = 0xB0000000) lives entirely inside PDPT[2], whose entry
 * every process copies at fork and whose PD is shared by reference - new
 * PD/PT entries created by km_expand are visible in all address spaces
 * automatically, and unmap_page clears leaf PTEs in the shared tables.
 */
void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped) {
    (void)vaddr;
    (void)pages;
    (void)mapped;
}
