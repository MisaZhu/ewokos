#include <kernel/kernel.h>
#include <kernel/hw_info.h>
sys_info_t _sys_info;

/*
 * BSP hook: opt in to placing DMA-shared contiguous runs (shm segments,
 * which the GPU/accelerators read and write) in the HIGH part of RAM on
 * boards well above 4GB, keeping the low 4GB free for one contiguous user
 * heap (apps can malloc >4GB). Only BSPs whose DMA masters are 64-bit clean
 * may return nonzero; the weak default keeps the legacy low layout (32-bit
 * DMA controllers / firmware mailbox bus addresses). The hard reachability
 * limit is always arch_dma_range() - this hook only picks placement inside
 * that range (see shm_init).
 */
__attribute__((weak))
int32_t arch_relocate_dma_high(void) {
    return 0;
}

__attribute__((weak))
int32_t arch_reserve_memory_pools(void) {
    return 0;
}

/*
 * Physical base of the general-RAM heap. Weak default: right after the
 * kmalloc bootstrap carve-out, so the kernel core (image + page-table pool
 * + bootstrap) stays a reserved prefix below the heap. The firmware hand-off
 * gap below the kernel (8gen3: 256MB) is NOT reclaimed - the live UEFI map
 * shows it holds DSP firmware carveouts and reserved regions, not dead RAM.
 */
__attribute__((weak))
ewokos_addr_t arch_allocable_phy_base(void) {
    return V2P(KMALLOC_BOOT_END);
}

/*
 * Kernel-core physical range [base, top): bootinfo + image + page-table pool
 * + bootstrap carve-out. Weak default empty: BSPs that don't report a core
 * range fall back to the reserved prefix below arch_allocable_phy_base() for
 * reporting. When nonzero, svc publishes it as sys_state.kernel_ram (the
 * honest kernel footprint) and kalloc clips its allocable-RAM counter against
 * it. On the prefix layout the core top equals the heap base.
 */
__attribute__((weak))
void arch_kernel_core_range(ewokos_addr_t* base, ewokos_addr_t* top) {
    *base = 0;
    *top = 0;
}

/*
 * Address span used to size the allocable L3 page-table pool. Weak default:
 * the whole direct-map span (top - phy_offset), because the weak linear map
 * covers it all. BSPs that map only the real DRAM runs (8gen3: discontiguous
 * banks with a 16GB hole left unmapped) override to the usable RAM size so
 * the pool doesn't pay for tables covering the never-mapped hole.
 */
__attribute__((weak))
ewokos_addr_t arch_allocable_pt_span(void) {
    return ALLOCABLE_PHY_MEM_SPAN;
}

/*
 * DMA-reachable physical range. sys_dma is no longer a reserved carve-out:
 * it is a page-aligned address constraint [base, top) that dynamic DMA
 * allocations must land inside, while the pages themselves stay part of
 * general allocable RAM. The weak default spans the whole allocable range
 * (coherent / 64-bit-clean DMA masters, e.g. QEMU virt). Boards whose DMA
 * masters only reach a subset of RAM override this (raspi5 VPU first 1GB,
 * orin 32-bit DMA below 4GB).
 */
__attribute__((weak))
void arch_dma_range(ewokos_addr_t* base, ewokos_addr_t* top) {
    *base = _sys_info.allocable_phy_mem_base;
    *top = _sys_info.allocable_phy_mem_top;
}

__attribute__((weak))
int32_t arch_clone_proc_vm(page_dir_entry_t* vm, page_dir_entry_t* kernel_vm) {
    (void)vm;
    (void)kernel_vm;
    return 0;
}

void sys_info_init(void) {
    sys_info_init_arch();

    _sys_info.kernel_base = KERNEL_BASE;

    _sys_info.mmio.v_base = MMIO_BASE;
    if(_sys_info.mmio.size > MMIO_MAX_SIZE)
        _sys_info.mmio.size = MMIO_MAX_SIZE;

    _sys_info.page_size = PAGE_SIZE;
}

/*
 * Publish sys_dma: a DMA-reachable physical address range (page-aligned),
 * NOT a reserved pool. Its pages remain general allocable RAM - normal
 * kalloc/kmalloc/user allocation uses them too; dma_alloc merely MUST draw
 * contiguous runs from inside the range (compacting via page_move when
 * fragmented) so limited DMA masters can reach its buffers.
 *
 * The BSP arch_dma_range() gives the hardware limit; the span defaults to
 * DMA_SHM_RANGE_DEFAULT (1G), intersected with that limit (only shrinks,
 * never widens). The range is a pure address cap: dma_alloc draws runs on
 * demand and sys_dma_alloc maps each buffer into the high DMA_V_BASE
 * window, so the span costs no per-process page tables (the old whole-range
 * per-fork identity pre-map was removed). Small boards are clamped to
 * arch_dma_range() automatically. The floor never drops below the allocable
 * heap base (kernel-core pages must not become DMA targets).
 * Reserved firmware/GPU pools inside the range are already kept out of the
 * free list by kalloc_arch, so contiguous scans skip them naturally.
 */
static void publish_sys_dma_range(void) {
    ewokos_addr_t db, dt;
    arch_dma_range(&db, &dt);
    ewokos_addr_t base = ALIGN_UP(db, PAGE_SIZE);
    ewokos_addr_t top = ALIGN_DOWN(dt, PAGE_SIZE);

    if(base < _sys_info.allocable_phy_mem_base)
        base = ALIGN_UP(_sys_info.allocable_phy_mem_base, PAGE_SIZE);
    if(top < base)
        top = base;
    ewokos_addr_t span = DMA_SHM_RANGE_DEFAULT;
    /* the identity DMA window must stay addressable: on 32-bit arches
       DMA_V_BASE + span must not wrap past the top of the VA space */
    ewokos_addr_t va_room = ~(ewokos_addr_t)0 - DMA_V_BASE;
    if(span > va_room)
        span = va_room;
    ewokos_addr_t ct = base + ALIGN_DOWN(span, PAGE_SIZE);
    if(ct < top)
        top = ct;

    _sys_info.sys_dma.phy_base = base;
    _sys_info.sys_dma.size = top - base;
    _sys_info.sys_dma.v_base = DMA_V_BASE;
}

void sys_info_config(void) {
    /* load_kernel_config() has already clamped this to the BSP's hardware
       limit.  Runtime scheduling and secondary-core bring-up use
       _sys_info.cores, so keep it in sync with the configured active count. */
    _sys_info.cores = _kernel_config.cores;

    /* general RAM starts at the BSP heap base (weak default: right after the
       kmalloc bootstrap carve-out); the kmalloc main window is a VA-only cap
       above the direct map, its pages come from this allocable span on demand
       (see mm/kmalloc.c) */
    _sys_info.allocable_phy_mem_base = arch_allocable_phy_base();

    /* Guarantee the kmalloc main window a minimum span: it sits above the
       direct map and below KMALLOC_VA_LIMIT, so when RAM fills
       MAX_USABLE_MEM_SIZE (QEMU virt: MAX_USABLE tracks -m) the gap would be
       zero and every post-enable kmalloc would fail. Cap the direct map top
       to leave KMALLOC_WINDOW_MIN. total_usable_mem_size is NOT touched: the
       bootstrap carve-out was already sized/mapped from it (refs array may
       simply be oversized). x86 pins its window elsewhere and sets
       KMALLOC_WINDOW_MIN 0, putting this cap above any possible top. */
    ewokos_addr_t win_cap = V2P(ALIGN_DOWN(KMALLOC_VA_LIMIT - KMALLOC_WINDOW_MIN, PAGE_SIZE));
    if(win_cap > _sys_info.allocable_phy_mem_base &&
            _sys_info.allocable_phy_mem_top > win_cap)
        _sys_info.allocable_phy_mem_top = win_cap;

    _sys_info.sys_dma.v_base = DMA_V_BASE;

    if(arch_reserve_memory_pools()) {
        /* BSP fully manages the physical layout (reserved GPU / firmware
           pools) and sets allocable_phy_mem_top itself. sys_dma is still a
           range constraint, not a carve-out: derive it from arch_dma_range
           unless the BSP already published one. */
        if(_sys_info.sys_dma.size == 0)
            publish_sys_dma_range();
        return;
    }

    /*
     * sys_dma: a DMA-reachable range constraint over general RAM, NOT a
     * reserved pool - normal memory allocation uses these pages too.
     */
    publish_sys_dma_range();
}
