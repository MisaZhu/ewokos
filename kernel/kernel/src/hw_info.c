#include <kernel/kernel.h>
#include <kernel/hw_info.h>
sys_info_t _sys_info;

/*
 * BSP hook: opt in to carving the identity-mapped sys_dma + shm_contig
 * windows from the top of RAM instead of right after the kernel image.
 * That frees the low 4GB for one contiguous user heap (apps can malloc
 * >4GB) but puts DMA buffers above the 32-bit address reach of limited
 * controllers (DWC2) and of the firmware mailbox (32-bit bus addresses) -
 * so only all-64-bit-clean platforms (QEMU virt) enable it. Weak default:
 * keep the legacy low layout.
 */
__attribute__((weak))
int32_t arch_relocate_dma_high(void) {
    return 0;
}

__attribute__((weak))
int32_t arch_reserve_memory_pools(void) {
    return 0;
}

__attribute__((weak))
int32_t arch_clone_proc_vm(page_dir_entry_t* vm, page_dir_entry_t* kernel_vm) {
    (void)vm;
    (void)kernel_vm;
    return 0;
}

static uint32_t get_kmalloc_size(void) {
    if(_kernel_config.kmalloc_size > 0) 
        return _kernel_config.kmalloc_size;
   
    uint32_t ret = 4*MB;

    if(_sys_info.total_phy_mem_size >= 8ull*GB)
        ret = 64*MB;
    else if(_sys_info.total_phy_mem_size >= 4ull*GB)
        ret = 32*MB;
    else if(_sys_info.total_phy_mem_size >= 2ull*GB)
        ret = 16*MB;
    else if(_sys_info.total_phy_mem_size >= 512*MB)
        ret = 8*MB;

#if defined(PAGE_SIZE_64K)
    /*
     * With 64KB granules each per-process top-level page directory grows to
     * 64KB. The default 128 proc_vm_t entries alone consume about 8MB, so the
     * historic 8MB kmalloc pool on 1GB boards is no longer sufficient.
     * PAGE_SIZE_64K is a page-granule config macro (only set by BSPs that build
     * with 64KB pages), not an architecture discriminator.
     */
    if(ret < 16*MB)
        ret = 16*MB;
#endif
    return ret;
}

static uint32_t get_dma_size(void) {
    uint32_t ret = 4*MB;

    if(_kernel_config.dma_size == 0) {
        if(_sys_info.total_phy_mem_size >= 8ull*GB)
            ret = 64*MB;
        else if(_sys_info.total_phy_mem_size >= 4ull*GB)
            ret = 64*MB;
        else if(_sys_info.total_phy_mem_size >= 2ull*GB)
            ret = 32*MB;
        else if(_sys_info.total_phy_mem_size >= 512*MB)
            ret = 8*MB;
    }
    else {
        ret = _kernel_config.dma_size;
    }
    return ret;
}


static uint32_t get_shm_contig_size(void) {
    uint32_t ret = _kernel_config.shm_contig_size;

    /*if(_kernel_config.shm_contig_size == 0) {
        if(_sys_info.total_phy_mem_size >= 8ull*GB)
            ret = 64*MB;
        else if(_sys_info.total_phy_mem_size >= 4ull*GB)
            ret = 16*MB;
        else if(_sys_info.total_phy_mem_size >= 2ull*GB)
            ret = 8*MB;
    }
    */
    return ret;
}

void sys_info_init(void) {
    sys_info_init_arch();

    _sys_info.kernel_base = KERNEL_BASE;

    _sys_info.mmio.v_base = MMIO_BASE;
    if(_sys_info.mmio.size > MMIO_MAX_SIZE)
        _sys_info.mmio.size = MMIO_MAX_SIZE;

    _sys_info.page_size = PAGE_SIZE;

    if(_sys_info.kmalloc_size == 0)
        _sys_info.kmalloc_size = 4*MB; //tmp size for kernel start
}

void sys_info_config(void) {
    /* load_kernel_config() has already clamped this to the BSP's hardware
       limit.  Runtime scheduling and secondary-core bring-up use
       _sys_info.cores, so keep it in sync with the configured active count. */
    _sys_info.cores = _kernel_config.cores;

    _sys_info.kmalloc_size = get_kmalloc_size();
    _sys_info.allocable_phy_mem_base = V2P(KMALLOC_END);

    if(_sys_info.sys_dma.size == 0)
        _sys_info.sys_dma.size = get_dma_size();
    if(_sys_info.shm_contig.size == 0)
        _sys_info.shm_contig.size = get_shm_contig_size();
    /* the contig shm VA window (SHM_CONTIG_BASE..SHM_BASE) is a static
       reservation that also anchors KMALLOC_VM below it; a slab larger than
       that window could never be fully mapped, so cap it here to keep the
       physical carve and the virtual window consistent. */
    if(_sys_info.shm_contig.size > SHM_CONTIG_VA_MAX)
        _sys_info.shm_contig.size = SHM_CONTIG_VA_MAX;

    _sys_info.sys_dma.v_base = DMA_V_BASE;
    /* GPU-only pool (GMMU-translated, no DMA32 reach requirement); the BSP
       reserves its physical range in arch_reserve_memory_pools. */
    _sys_info.sys_dma_gpu.size = _kernel_config.gpu_dma_size;
    _sys_info.sys_dma_gpu.v_base = DMA_END;

    if(arch_reserve_memory_pools())
        return;

    /*
     * On boards with RAM well above 4GB, optionally carve the
     * identity-mapped shm-contig + sys_dma windows from the TOP of RAM
     * instead of right after the kernel image. The user sbrk heap then
     * grows contiguously from the end of the ELF across the 4GB mark
     * (apps can malloc >4GB) without colliding with those user-half
     * identity mappings, and small processes keep 32-bit-safe low heap
     * pointers. BSPs opt in through the weak arch_relocate_dma_high()
     * hook (default 0 keeps the legacy low layout on every platform).
     */
    if(arch_relocate_dma_high() &&
            (_sys_info.phy_offset + _sys_info.total_usable_mem_size) >
            (6ull*GB + _sys_info.sys_dma.size + _sys_info.shm_contig.size)) {
        ewokos_addr_t ram_top = _sys_info.phy_offset +
            _sys_info.total_usable_mem_size;
        _sys_info.sys_dma.phy_base = ram_top - _sys_info.sys_dma.size;
        _sys_info.shm_contig.phy_base = _sys_info.sys_dma.phy_base -
            _sys_info.shm_contig.size;
        _sys_info.shm_contig.v_base = 0; //unused.
        /*the whole region between the kernel image and the high carve-outs
          stays allocatable*/
        _sys_info.allocable_phy_mem_top = _sys_info.shm_contig.phy_base;
        return;
    }

    _sys_info.sys_dma.phy_base = _sys_info.allocable_phy_mem_base;
    _sys_info.allocable_phy_mem_base += _sys_info.sys_dma.size;

    /* physically-contiguous slab for IPC_CONTIG shm segments, carved right
       after the dma window with a default size. kernel.conf "shm_contig_size"
       re-carves it (a fresh reservation, so it still lands after a relocated
       dma window) */
    _sys_info.shm_contig.phy_base = _sys_info.allocable_phy_mem_base;
    _sys_info.shm_contig.v_base = 0; //unused.
    _sys_info.allocable_phy_mem_base += _sys_info.shm_contig.size;
}
