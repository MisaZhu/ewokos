#ifndef HW_INFO_H
#define HW_INFO_H

#include <stdint.h>
#include <sysinfo.h>
#include <mm/mmu.h>

extern sys_info_t _sys_info;
extern ewokos_addr_t   _core_base_offset;

extern void       sys_info_init_arch(void);
extern void       sys_info_init(void);
/* BSP hook: report the physical address range [base, top) that DMA masters
 * can reach (page-aligned by the caller). DMA allocations are constrained to
 * this range but are NOT carved out of general RAM. Weak default covers the
 * whole allocable span (coherent / full-range DMA, e.g. QEMU virt). Boards
 * with limited DMA masters (raspi5 VPU first 1GB, orin 32-bit DMA) override. */
extern void       arch_dma_range(ewokos_addr_t* base, ewokos_addr_t* top);
/* BSP hook: nonzero opts in to placing DMA-shared shm runs above 4GB when
 * RAM is well above it, keeping the low 4GB for one contiguous user heap.
 * Only 64-bit-clean DMA masters may opt in; weak default 0 (legacy low). */
extern int32_t    arch_relocate_dma_high(void);
/* Return nonzero after the BSP has reserved any firmware-safe GPU pools.
 * Reserved pools must be excluded from kalloc_arch(). Zero retains the
 * legacy layout. */
extern int32_t    arch_reserve_memory_pools(void);
/* BSP hook: direct-map the allocable physical span [base, top). Weak default
 * linear-maps the whole span; BSPs with discontiguous DRAM (8gen3: a 16GB
 * physical hole between the two RAM banks) override to map ONLY the real
 * DRAM runs, leaving the hole unmapped (speculation on non-existent DRAM
 * can raise bus errors / SError). */
extern int32_t    arch_map_allocable_pages(page_dir_entry_t* vm);
/* BSP hook: physical base of the general-RAM heap. Weak default sits right
 * after the kmalloc bootstrap carve-out (kernel core = reserved prefix). The
 * firmware hand-off gap below the kernel is NOT reclaimed (it holds DSP
 * firmware carveouts / reserved regions, not dead RAM). */
extern ewokos_addr_t arch_allocable_phy_base(void);
/* BSP hook: kernel-core physical range [base, top) (bootinfo + image +
 * page-table pool + bootstrap). Weak default empty (core is the prefix below
 * the heap). When nonzero it is published as sys_state.kernel_ram (honest
 * kernel footprint) and drives the allocable-RAM counter clip. */
extern void       arch_kernel_core_range(ewokos_addr_t* base, ewokos_addr_t* top);
/* BSP hook: address span used to size the allocable L3 page-table pool. Weak
 * default = whole direct-map span (weak linear map covers it all). BSPs that
 * map only real DRAM runs (8gen3: 16GB hole left unmapped) override to usable
 * RAM size so the pool skips tables for the never-mapped hole. */
extern ewokos_addr_t arch_allocable_pt_span(void);
/* Arch hook: SYS_CPU_FEAT_* bits of the boot CPU, read from the ID registers
 * (EL0 cannot). Weak default 0 = no optional ISA extensions advertised. */
extern uint32_t   arch_cpu_features(void);
extern void       arch_vm(page_dir_entry_t* vm);
extern int32_t    arch_clone_proc_vm(page_dir_entry_t* vm, page_dir_entry_t* kernel_vm);
extern void       kalloc_arch(void);
extern void       sys_info_config(void);
#endif
