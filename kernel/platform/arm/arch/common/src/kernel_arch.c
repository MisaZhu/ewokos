/*
 * ARM (32-bit) kernel arch hooks.
 *
 * Strong override of the weak default in the common kernel/kernel/src/kernel.c
 * (declared in <kernel/kernel.h>). It reproduces the `__arm__` clone_kernel_vm()
 * that used to live inline in the common kernel.c, so that file stays free of
 * architecture #if macros. The other kernel.c arch hooks (arch_show_config,
 * arch_kernel_entry_early, arch_slave_resolve_core) keep their weak defaults on
 * ARM.
 */
#include <kernel/kernel.h>
#include <kernel/hw_info.h>
#include <kernel/proc.h>
#include <mm/mmu.h>
#include <kstring.h>

void arch_set_proc_vm(page_dir_entry_t* vm) {
    uint32_t kernel_dir_base = PAGE_DIR_INDEX(KERNEL_BASE);

    memset(vm, 0, PAGE_DIR_SIZE);

    /*
     * Share the kernel high-half L1 entries so processes reuse the same 1KB
     * second-level tables for kernel image, direct-mapped RAM, MMIO and vectors.
     */
    for(uint32_t i = kernel_dir_base; i < PAGE_DIR_NUM; i++) {
        vm[i] = _kernel_info.kernel_vm[i];
    }

    /* No whole-range DMA identity pre-map: sys_dma_alloc() maps each buffer on
     * demand into the high DMA_V_BASE window, and kernel-owned DMA is mapped by
     * its BSP caller, so the range size costs no per-process page tables. Boards
     * that need private low-half mappings extend arch_clone_proc_vm(). */
    if(arch_clone_proc_vm(vm, _kernel_info.kernel_vm) != 0)
        return;
    flush_dcache();
    flush_tlb();
}

/*
 * kmalloc window growth: L1 (1MB slot) entries are shared by value at fork,
 * so a slot first populated by km_expand AFTER a process was created must be
 * copied into every live process VM (the 1KB L2 tables below it are shared
 * by reference and stay current automatically). Shrink needs no sync:
 * unmap_page only clears leaf PTEs inside those shared L2 tables.
 */
void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped) {
    if(!mapped || pages == 0)
        return;
    uint32_t first = PAGE_DIR_INDEX(vaddr);
    uint32_t last = PAGE_DIR_INDEX(vaddr + pages*PAGE_SIZE - 1);
    for(int32_t pid = 0; pid < (int32_t)_kernel_config.max_task_num; pid++) {
        proc_t* p = proc_get(pid);
        if(p == NULL || p->info.type != TASK_TYPE_PROC ||
                p->space == NULL || p->space->vm == NULL ||
                p->space->vm == _kernel_info.kernel_vm)
            continue;
        for(uint32_t i = first; i <= last; i++)
            p->space->vm[i] = _kernel_info.kernel_vm[i];
        flush_dcache();
    }
    flush_tlb();
}
