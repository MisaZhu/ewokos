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
#include <kprintf.h>
#include <sysinfo.h>
#include <stddef.h>

#define SPLIT_ADDR(x) ((uint32_t)(((uint64_t)(x)) >> 32)), ((uint32_t)(x))

void arch_kernel_entry_early(void) {
    __asm__ volatile("cli");
}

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
          "  max task total       %d\n"
          "-----------------------------------------------------\n",
            _sys_info.machine,
            _sys_info.arch, PAGE_SIZE/1024,
            _kernel_config.cores,
            _kernel_config.timer_freq,
            SPLIT_ADDR(_sys_info.phy_offset),
            (uint32_t)(_sys_info.total_phy_mem_size/(1*MB)),
            (uint32_t)(_sys_info.total_usable_mem_size / (1*MB)),
            SPLIT_ADDR(_sys_info.mmio.phy_base), SPLIT_ADDR(_sys_info.mmio.v_base), (uint32_t)(_sys_info.mmio.size/(1*MB)),
            SPLIT_ADDR(V2P(_kernel_start)), SPLIT_ADDR(V2P(_kernel_end)), (uint32_t)((_kernel_end - _kernel_start) / (1*KB)),
            SPLIT_ADDR(V2P(KERNEL_VSYSCALL_INFO_BASE)), SPLIT_ADDR(V2P(KERNEL_VSYSCALL_INFO_END)), (uint32_t)(KERNEL_VSYSCALL_INFO_SIZE / (1*KB)),
            SPLIT_ADDR(V2P(KERNEL_PAGE_DIR_BASE)), SPLIT_ADDR(V2P(KERNEL_PAGE_DIR_END)), (uint32_t)(KERNEL_PAGE_DIR_SIZE / (1*KB)),
            SPLIT_ADDR(V2P(ALLOCABLE_PAGE_DIR_BASE)), SPLIT_ADDR(V2P(ALLOCABLE_PAGE_DIR_END)), (uint32_t)(ALLOCABLE_PAGE_DIR_SIZE / (1*MB)),
            SPLIT_ADDR(V2P(KMALLOC_BOOT_BASE)), SPLIT_ADDR(V2P(KMALLOC_BOOT_END)), (uint32_t)(KMALLOC_BOOT_SIZE / (1*MB)),
            SPLIT_ADDR(KMALLOC_BASE), SPLIT_ADDR(KMALLOC_END), (uint32_t)((KMALLOC_END - KMALLOC_BASE) / (1*MB)),
            SPLIT_ADDR(_sys_info.sys_dma.phy_base), SPLIT_ADDR(_sys_info.sys_dma.phy_base+_sys_info.sys_dma.size), (uint32_t)(_sys_info.sys_dma.size/(1*MB)),
            SPLIT_ADDR(_sys_info.allocable_phy_mem_base), SPLIT_ADDR(_sys_info.allocable_phy_mem_top), (uint32_t)(get_free_mem_size() / (1*MB)),
            _kernel_config.max_task_num);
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
    /* the direct map spans PDPT[2..] up to the 64GB usable ceiling, so share
     * every kernel high-half PDPT entry by value, not just [2] and [3]. */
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
 * kmalloc window sync is a no-op on x86: the window (PML4[1] PDPT[0], capped
 * at 96MB below KMALLOC_VA_LIMIT) is shared by every process through the
 * copied kernel PDPT entry and its shared PD - new PD/PT entries created by
 * km_expand are visible in all address spaces automatically, and unmap_page
 * clears leaf PTEs in the shared tables.
 */
void arch_sync_kmalloc(ewokos_addr_t vaddr, uint32_t pages, int32_t mapped) {
    (void)vaddr;
    (void)pages;
    (void)mapped;
}
