/*
 * AArch64 kernel arch hooks.
 *
 * Strong override of the weak default in the common kernel/kernel/src/kernel.c
 * (declared in <kernel/kernel.h>). It reproduces the `__aarch64__` branch that
 * used to live inline in the common show_config(): aarch64 addresses are
 * 64-bit, so each is printed as a hi/lo word pair. Keeping it here lets the
 * common kernel.c stay free of architecture #if macros.
 */
#include <mm/mmu.h>
#include <mm/kalloc.h>
#include <kstring.h>
#include <kernel/boot.h>
#include <kernel/kernel.h>
#include <kernel/hw_info.h>
#include <kernel/proc.h>
#include <kprintf.h>
#include <sysinfo.h>

#define SPLIT_ADDR(x) ((uint32_t)(((uint64_t)(x)) >> 32)), ((uint32_t)(x))

void arch_show_config(void) {
    printf("\n"
          "  machine              %s\n" 
          "  arch                 %s-%dk\n"
          "  cores                %d\n"
          "  kernel_timer_freq    %d\n"
          "  mem_offset           0x%08x%08x\n"
          "  phy mem size         %d MB\n"
          "  usable mem size      %d MB\n"
          "  mmio_base            Phy:0x%08x%08x V:0x%08x%08x (%d MB)\n"
          "  kernel image         Phy:0x%08x%08x ~ 0x%08x%08x (%d KB)\n"
          "  vsyscall info        Phy:0x%08x%08x ~ 0x%08x%08x (%d KB)\n"
          "  kernel page dir      Phy:0x%08x%08x ~ 0x%08x%08x (%d KB)\n"
          "  allocable page dir   Phy:0x%08x%08x ~ 0x%08x%08x (%d MB)\n"
          "  kmalloc boot         Phy:0x%08x%08x ~ 0x%08x%08x (%d MB)\n"
          "  kmalloc window       V:0x%08x%08x ~ 0x%08x%08x (%d MB max)\n"
          "  sys_dma_base         Phy:0x%08x%08x ~ 0x%08x%08x (%d MB)\n"
          "  allocable mem info   Phy:0x%08x%08x ~ 0x%08x%08x (%d MB)\n"
          "  max proc num         %d\n"
          "  max task total       %d\n"
          "  max task per proc    %d\n"
          "-----------------------------------------------------\n",
            _sys_info.machine,
            _sys_info.arch, PAGE_SIZE/1024,
            _kernel_config.cores,
            _kernel_config.timer_freq,
            SPLIT_ADDR(_sys_info.phy_offset),
            _sys_info.total_phy_mem_size/(1*MB),
            _sys_info.total_usable_mem_size / (1*MB),
            SPLIT_ADDR(_sys_info.mmio.phy_base), SPLIT_ADDR(_sys_info.mmio.v_base), _sys_info.mmio.size/(1*MB),
            SPLIT_ADDR(V2P(_kernel_start)), SPLIT_ADDR(V2P(_kernel_end)), (_kernel_end - _kernel_start) / (1*KB),
            SPLIT_ADDR(V2P(KERNEL_VSYSCALL_INFO_BASE)), SPLIT_ADDR(V2P(KERNEL_VSYSCALL_INFO_END)), KERNEL_VSYSCALL_INFO_SIZE / (1*KB),
            SPLIT_ADDR(V2P(KERNEL_PAGE_DIR_BASE)), SPLIT_ADDR(V2P(KERNEL_PAGE_DIR_END)), KERNEL_PAGE_DIR_SIZE / (1*KB),
            SPLIT_ADDR(V2P(ALLOCABLE_PAGE_DIR_BASE)), SPLIT_ADDR(V2P(ALLOCABLE_PAGE_DIR_END)), ALLOCABLE_PAGE_DIR_SIZE / (1*MB),
            SPLIT_ADDR(V2P(KMALLOC_BOOT_BASE)), SPLIT_ADDR(V2P(KMALLOC_BOOT_END)), KMALLOC_BOOT_SIZE / (1*MB),
            SPLIT_ADDR(KMALLOC_BASE), SPLIT_ADDR(KMALLOC_END), (KMALLOC_END - KMALLOC_BASE) / (1*MB),
            SPLIT_ADDR(_sys_info.sys_dma.phy_base), SPLIT_ADDR(_sys_info.sys_dma.phy_base+_sys_info.sys_dma.size), _sys_info.sys_dma.size/(1*MB),
            SPLIT_ADDR(_sys_info.allocable_phy_mem_base), SPLIT_ADDR(_sys_info.allocable_phy_mem_top), (uint32_t)(get_free_mem_size() / (1*MB)),
            _kernel_config.max_proc_num,
            _kernel_config.max_task_num,
            _kernel_config.max_task_per_proc);
}

/*
 * Strong override of the weak default in the common kernel.c: share the kernel
 * high-half tables directly so each process does not rebuild the full
 * allocable-RAM direct map, and keep only the user half private. Reproduces the
 * `__aarch64__` clone_kernel_vm() that used to live inline in kernel.c.
 */
void arch_set_proc_vm(page_dir_entry_t* vm) {
    uint32_t kernel_l1_base = PAGE_ROOT_INDEX(KERNEL_BASE);

    memset(vm, 0, PAGE_DIR_SIZE);

    for(uint32_t i = kernel_l1_base; i < PAGE_DIR_NUM; i++) {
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
 * kmalloc window growth: root entries are shared by value at fork, so a
 * root slot first populated by km_expand AFTER a process was created must
 * be copied into every live process VM (the L1/L2/L3 tables below it are
 * shared by reference and stay current automatically). Shrink needs no
 * sync: unmap_page only clears leaf PTEs inside those shared tables.
 */
void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped) {
    if(!mapped || pages == 0)
        return;
    uint32_t first = PAGE_ROOT_INDEX(vaddr);
    uint32_t last = PAGE_ROOT_INDEX(vaddr + pages*PAGE_SIZE - 1);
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
