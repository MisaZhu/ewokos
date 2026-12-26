#include <kernel/hw_info.h>
#include <kernel/kernel.h>
#include <kernel/system.h>
#include <mm/mmu.h>
#include <mm/kalloc.h>
#include <kstring.h>
#include <kprintf.h>
#include <stdbool.h>
#include <stdint.h>

#ifdef __aarch64__
#include <virt_platform.h>
#endif

#ifdef KERNEL_SMP
#include <kernel/core.h>
#include "virt_mpidr.h"
#endif

ewokos_addr_t _core_base_offset = 0;
uint32_t _pi4 = 0;

#define FB_SIZE (0*MB)

#ifdef __aarch64__
uint64_t virt_ramdisk_base = 0;
uint64_t virt_ramdisk_size = 0;
uint32_t virt_ramdisk_flags = 0;

static virt_bootinfo_t _bi;
static int32_t _bi_valid = 0;
static uint64_t _fb_size = 0;

static void bootinfo_load(void) {
    virt_bootinfo_t* src = (virt_bootinfo_t*)(KERNEL_BASE +
            (VIRT_BOOTINFO_PHYS - VIRT_RAM_BASE));

    if(src->magic != VIRT_BOOTINFO_MAGIC ||
            src->version != VIRT_BOOTINFO_VERSION ||
            src->ram_base != VIRT_RAM_BASE ||
            src->kernel_phys != VIRT_KERNEL_PHYS ||
            src->rd_size > UINT32_MAX) {
        _bi_valid = 0;
        return;
    }
    memcpy(&_bi, src, sizeof(_bi));
    _bi_valid = 1;
    virt_ramdisk_base = _bi.rd_base;
    virt_ramdisk_size = _bi.rd_size;
    virt_ramdisk_flags = _bi.rd_flags;
    if(_bi.fb_pitch != 0 && _bi.fb_height != 0 &&
            _bi.fb_height <= UINT64_MAX / _bi.fb_pitch) {
        _fb_size = (uint64_t)_bi.fb_pitch * _bi.fb_height;
        _fb_size = (_fb_size + PAGE_SIZE - 1) & ~(uint64_t)(PAGE_SIZE - 1);
    }
}

typedef struct {
    uint64_t base;
    uint64_t top;
} virt_mem_range_t;

static uint32_t memory_exclusions(virt_mem_range_t* ex) {
    uint32_t n = 0;
#define ADD_EXCL(b, s) do { \
        uint64_t _b = (b); \
        uint64_t _s = (s); \
        if(_s != 0 && n < 4) { \
            ex[n].base = _b; \
            ex[n].top = _s > UINT64_MAX - _b ? UINT64_MAX : _b + _s; \
            n++; \
        } \
    } while(0)

    /* sys_dma / shm runs are range constraints over general RAM now, not
       carve-outs: their pages stay in the heap, so only firmware regions
       are punched out of the allocator. */
    ADD_EXCL(virt_ramdisk_base, virt_ramdisk_size);
    ADD_EXCL(_bi.fb_addr, _fb_size);
#undef ADD_EXCL
    return n;
}

static int32_t memory_map_valid(void) {
    uint64_t bytes;
    uint64_t map_top = VIRT_BOOTINFO_PHYS + VIRT_BOOTINFO_SIZE;
    if(!_bi_valid || _bi.memmap_count == 0 ||
            _bi.memmap_dsize < sizeof(virt_efi_memdesc_t) ||
            (_bi.memmap_dsize & 7) != 0 ||
            _bi.memmap_addr < VIRT_BOOTINFO_PHYS + 0x1000 ||
            _bi.memmap_addr >= map_top)
        return 0;
    if(_bi.memmap_count > (VIRT_BOOTINFO_SIZE - 0x1000) / _bi.memmap_dsize)
        return 0;
    bytes = (uint64_t)_bi.memmap_count * _bi.memmap_dsize;
    return bytes <= map_top - _bi.memmap_addr;
}

static int32_t usable_descriptor(uint32_t index, uint64_t* base, uint64_t* top) {
    const virt_efi_memdesc_t* d = (const virt_efi_memdesc_t*)P2V(
            _bi.memmap_addr + (uint64_t)index * _bi.memmap_dsize);
    if(!VIRT_MEM_USABLE(d->type) || d->pages == 0 ||
            d->pages > (UINT64_MAX - d->phys_start) / 4096ULL)
        return 0;
    *base = d->phys_start;
    *top = *base + d->pages * 4096ULL;
    return 1;
}
#endif

void sys_info_init_arch(void) {
    memset(&_sys_info, 0, sizeof(sys_info_t));

#ifdef __aarch64__
    bootinfo_load();
    _sys_info.phy_offset = VIRT_RAM_BASE;
    _sys_info.total_phy_mem_size = _bi_valid ? _bi.ram_size : 8ULL * GB;
    strcpy(_sys_info.arch, "aarch64");
#else
    _sys_info.phy_offset = 0x40000000;
    /* Match QEMU's -m: the Makefile passes -DVIRT_ARM_RAM_MB=$(QEMU_MEM).
       Overstating RAM makes the allocator walk page tables past backed
       memory and hang early in boot (same failure as the aarch64 note). */
#ifndef VIRT_ARM_RAM_MB
#define VIRT_ARM_RAM_MB 1024
#endif
    _sys_info.total_phy_mem_size = (ewokos_addr_t)VIRT_ARM_RAM_MB*MB;
    strcpy(_sys_info.arch, "armv7");
#endif
    _sys_info.vector_base = 0x40000000;
    _sys_info.total_usable_mem_size = _sys_info.total_phy_mem_size;
    _sys_info.mmio.phy_base = 0x8000000;
    strcpy(_sys_info.machine, "virt");

    if(_sys_info.total_usable_mem_size > MAX_USABLE_MEM_SIZE)
        _sys_info.total_usable_mem_size = MAX_USABLE_MEM_SIZE;

    _sys_info.mmio.size = 64*MB;

    if(_sys_info.total_usable_mem_size <= 1*GB) {
        _sys_info.allocable_phy_mem_top = _sys_info.phy_offset +
            _sys_info.total_usable_mem_size - FB_SIZE;
    }
    else {
        _sys_info.allocable_phy_mem_top = _sys_info.phy_offset + _sys_info.total_usable_mem_size;
    }

#ifdef KERNEL_SMP
    _sys_info.cores = get_cpu_cores();
    timer_init();
#else
    _sys_info.cores = 1;
#endif

#if __aarch64__
    _sys_info.vector_base = (ewokos_addr_t)&interrupt_table_start;
    virt_platform_data_t pd;
    memset(&pd, 0, sizeof(pd));
    pd.rd.size = (uint32_t)virt_ramdisk_size;
    pd.rd.flags = virt_ramdisk_flags;
    pd.rd.phy_base = virt_ramdisk_base;
    pd.rd.boot_source = _bi_valid ? _bi.boot_source : VIRT_BOOT_SOURCE_UNKNOWN;
    memcpy(_sys_info.platform_data, &pd,
            sizeof(pd) < PLATFORM_DATA_SIZE ? sizeof(pd) : PLATFORM_DATA_SIZE);
#endif
}

void arch_vm(page_dir_entry_t* vm) {
#ifdef __aarch64__
    if(virt_ramdisk_size != 0)
        map_pages(vm, P2V(virt_ramdisk_base), virt_ramdisk_base,
                virt_ramdisk_base + virt_ramdisk_size,
                AP_RW_D, PTE_ATTR_WRBACK);
#endif
}

int32_t arch_relocate_dma_high(void) {
    /* QEMU virt: every DMA user is 64-bit clean, so shm runs (GPU/accelerator
       exchange buffers) can sit above 4GB when RAM is well above it, freeing
       one contiguous >4GB user heap. Real boards keep the legacy low layout
       (32-bit DMA controllers, 32-bit firmware mailbox bus addresses). */
    return 1;
}

int32_t arch_clone_proc_vm(page_dir_entry_t* vm, page_dir_entry_t* kernel_vm) {
    (void)vm;
    (void)kernel_vm;
    return 0;
}


#ifdef KERNEL_SMP
#if __aarch64__
static unsigned long psci_cpu_on(unsigned long target_cpu, unsigned long entry_point)
{
    unsigned long ret;
    // Invoke PSCI_CPU_ON through HVC with the target CPU ID and entry address.
    __asm__ volatile(
        "mov x0, %1\n"          // PSCI_CPU_ON_64
        "mov x1, %2\n"          // target_cpu (MPIDR)
        "mov x2, %3\n"          // entry_point (physical address)
        "mov x3, 0\n"           // context_id (usually 0)
        "hvc #0\n"
        "mov %0, x0"            // Return value
        : "=r" (ret)
        : "r" (0xc4000003), "r" (target_cpu), "r" (entry_point)
        : "x0", "x1", "x2", "x3", "memory"
    );
    return ret; // 0 means success, non-zero indicates an error
}

/* PSCI AFFINITY_INFO_64: 0 = on, 1 = off for a present MPIDR; QEMU answers
   a negative error (INVALID_PARAMETERS) for MPIDRs it does not back, so a
   negative result means "core absent" without booting anything. Takes the
   raw MPIDR; callers translate logical ids via VIRT_CORE_TO_MPIDR. */
uint32_t psci_affinity_info(uint32_t mpidr) {
    unsigned long ret;
    __asm__ volatile(
        "mov x0, %1\n"          // PSCI_AFFINITY_INFO_64
        "mov x1, %2\n"          // target affinity (MPIDR)
        "mov x2, 0\n"           // lowest affinity level
        "hvc #0\n"
        "mov %0, x0"
        : "=r" (ret)
        : "r" (0xc4000004), "r" ((unsigned long)mpidr)
        : "x0", "x1", "x2", "memory"
    );
    return (uint32_t)ret;
}
extern char __entry[];
inline void __attribute__((optimize("O0"))) start_core(uint32_t core_id) {
    flush_dcache();
    /* QEMU virt packs MPIDR with 16 cores per Aff1 (virt_cpu_mp_affinity):
       past core 15 the logical id is not the raw MPIDR. */
    unsigned long ret = psci_cpu_on(VIRT_CORE_TO_MPIDR(core_id), __entry);
    if(ret != 0) {
        printf("\npsci CPU_ON core %d failed: %ld\n", core_id, (long)ret);
    }
}
#else
static uint32_t psci_cpu_on(uint32_t target_cpu, ewokos_addr_t entry_point)
{
    uint32_t ret;
    __asm__ volatile(
        "mov r0, %1\n"
        "mov r1, %2\n"
        "mov r2, %3\n"
        "mov r3, %4\n"
        "hvc #0\n"
        "mov %0, r0\n"
        : "=r" (ret)
        : "r" (0x84000003u), "r" (target_cpu), "r" (entry_point), "r" (target_cpu)
        : "r0", "r1", "r2", "r3", "memory"
    );
    return ret;
}

/* PSCI AFFINITY_INFO_32, same presence probe as the aarch64 branch. */
uint32_t psci_affinity_info(uint32_t core_id) {
    uint32_t ret;
    __asm__ volatile(
        "mov r0, %1\n"
        "mov r1, %2\n"
        "mov r2, #0\n"
        "hvc #0\n"
        "mov %0, r0\n"
        : "=r" (ret)
        : "r" (0x84000004u), "r" (core_id)
        : "r0", "r1", "r2", "memory"
    );
    return ret;
}

extern char __entry[];
inline void __attribute__((optimize("O0"))) start_core(uint32_t core_id) {
    /*
     * __entry is linked into the low physical image on ARM32 virt, so pass the
     * symbol value directly as the PSCI reset vector. QEMU virt exposes MPIDR
     * affinity values as linear cpu ids for the first cluster, so core_id can
     * be passed through directly here.
     */
    psci_cpu_on(core_id, (ewokos_addr_t)__entry);
}
#endif
#endif

void kalloc_arch(void) {
#ifdef __aarch64__
    if(_bi_valid) {
        virt_mem_range_t ex[4];
        uint32_t n = memory_exclusions(ex);
        ewokos_addr_t base = _sys_info.allocable_phy_mem_base;
        ewokos_addr_t top = _sys_info.allocable_phy_mem_top;
        if(!memory_map_valid()) {
            kout_str("virt: invalid UEFI memory map; refusing unsafe allocation\n");
            halt();
        }
        for(uint32_t i = 1; i < n; i++) {
            virt_mem_range_t key = ex[i];
            int32_t j = (int32_t)i - 1;
            while(j >= 0 && ex[j].base > key.base) {
                ex[j + 1] = ex[j];
                j--;
            }
            ex[j + 1] = key;
        }
        for(uint32_t m = 0; m < _bi.memmap_count; m++) {
            uint64_t range_base, range_top;
            if(!usable_descriptor(m, &range_base, &range_top))
                continue;
            if(range_base < base)
                range_base = base;
            if(range_top > top)
                range_top = top;
            if(range_top <= range_base)
                continue;
            ewokos_addr_t cur = range_base;
            for(uint32_t i = 0; i < n; i++) {
                if(ex[i].top <= cur || ex[i].base >= range_top)
                    continue;
                if(ex[i].base > cur)
                    kalloc_append(P2V(cur), P2V(ex[i].base));
                if(ex[i].top > cur)
                    cur = ex[i].top;
            }
            if(cur < range_top)
                kalloc_append(P2V(cur), P2V(range_top));
        }
        return;
    }
#endif
    kalloc_append(P2V(_sys_info.allocable_phy_mem_base), P2V(_sys_info.allocable_phy_mem_top));
}
