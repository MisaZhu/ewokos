#ifndef KALLOC_H
#define KALLOC_H

#include <stdint.h>
#include <stdbool.h>
#include <ewokos_config.h>

typedef struct PageList {
	struct PageList *next;
	struct PageList *prev;
} page_list_t;

typedef uint32_t page_ref_t;

typedef struct {
	page_ref_t* refs;
	uint32_t max;
	ewokos_addr_t phy_base;
} pages_ref_t;

extern pages_ref_t _pages_ref;
uint32_t page_ref_index(ewokos_addr_t paddr);

void kalloc_reset(void);
/* Boot-only: allow the allocator spinlocks to take mcore_lock. Must be called
 * after the CPU has switched to the real (Normal memory) kernel page dir; the
 * early boot page table maps the image Strongly-ordered, where LDREX/STREX is
 * undefined (see kalloc.c). */
void kalloc_locks_enable(void);
/* Boot-only: drain the free lists after the direct map is built so leftover
 * early page-table pool pages never stay available as general RAM. */
void kalloc_free_list_reset(void);
/* exported function declarations */
uint32_t kalloc_append(ewokos_addr_t start, ewokos_addr_t end);
void *kalloc_page(void);
void kfree_page(void *page);
void *kalloc1k(void);
void kfree1k(void *page);
ewokos_addr_t get_free_mem_size(void);
/* Free bytes in split-page 1K chunks (not counted by get_free_mem_size). */
ewokos_addr_t get_free_1k_size(void);
/* General-RAM bytes actually managed by the page allocator (heap span only,
 * firmware-reserved holes excluded). */
ewokos_addr_t get_allocable_ram_size(void);

/* Allocate the physical-page occupancy bitmap (one bit per allocable page,
 * indexed like _pages_ref). Called once at boot after _pages_ref.max is set. */
void kalloc_busy_init(uint32_t max_pages);
/* Register a physical reserve range [lo, hi) kept for contiguous-run
 * claimers: free pages inside it are segregated away from the LIFO head and
 * handed out by kalloc_page only as a last resort, so general allocation
 * (unmovable kernel pages above all) does not litter the range. The free
 * list is partitioned [general | shm-reserve | dma-reserve]; last_resort == 0
 * registers the shm range (consumed first among reserves), == 1 the dma range
 * (consumed last, so its bottom stays free under a near-full-RAM load).
 * Called by dma_init / shm_init BEFORE the boot populate: boot appends then
 * route pages in place (no full-list walk). A post-boot call rebuilds the
 * partition from both registered ranges instead; membership and the
 * occupancy bitmap are unchanged either way. hi == 0 disables that range. */
void kalloc_reserve_range(ewokos_addr_t lo, ewokos_addr_t hi, int last_resort);
/* End the boot ascending-append mode after kalloc_arch(): general frees
 * switch to LIFO prepend at the list head. */
void kalloc_boot_append_done(void);
/* Carve a dedicated page-table pool out of the general free-list head at
 * boot (after dma_init / shm_init registered the reserves, so the head is
 * general RAM outside both contiguity-critical ranges). Page-table pages
 * are refs == 0 and unmovable by compaction (they are referenced by parent
 * TABLE descriptors, not leaf PTEs), so letting general allocation place
 * them inside the shm / dma ranges poisons every compaction window there
 * under a near-full-RAM load. The pool keeps them out permanently. */
void kalloc_pt_pool_init(void);
/* Allocate / free one page-table page. Tables come from the dedicated pool
 * (never from the reserve ranges); when the pool is exhausted allocation
 * falls back to kalloc_page (general first, reserves last resort) and free
 * routes by ownership, so worst-case behavior degrades to the pre-pool
 * allocator instead of failing. */
void *kalloc_page_table(void);
void kfree_page_table(void *page);
/* Claim npages physically-contiguous free pages inside [phy_lo, phy_hi)
 * (absolute physical addresses; phy_hi == 0 means no upper bound); returns
 * the kernel direct-map VA of the base or NULL. */
void *kalloc_contig(uint32_t npages, ewokos_addr_t phy_lo, ewokos_addr_t phy_hi);
/* kalloc_contig with a page_move compaction fallback; same return contract.
 * Caller holds the kernel lock on entry and exit. On SMP with may_yield != 0
 * the compaction scan runs in bounded rendezvous quanta and briefly drops
 * both the rendezvous and the kernel lock between them, so other cores'
 * syscalls and IRQs are not stalled for the whole evacuation; no allocator
 * or mapping state is assumed stable across a quantum gap. Pass may_yield
 * == 0 when a secondary spinlock is held across the call (e.g. _shm_spin):
 * dropping the BKL there would invert the lock order and deadlock, so the
 * scan runs as one work-bounded pass instead (budget exhaustion degrades
 * to NULL like an exhausted range). */
void *kalloc_contig_compact(uint32_t npages, ewokos_addr_t phy_lo, ewokos_addr_t phy_hi,
        int may_yield);
/* Return a kalloc_contig run to the page allocator. */
void kfree_contig(void *base, uint32_t npages);

#endif
