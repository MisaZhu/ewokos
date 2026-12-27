#include <mm/mmu.h>
#include <mm/kalloc.h>
#include <kstring.h>
#include <stddef.h>
#include <kernel/system.h>
#include <kernel/kernel.h>
#include <stdio.h>

/*
 * map_page adds to the given virtual memory the mapping of a single virtual page
 * to a physical page.
 * Notice: virtual and physical address inputed must be all aliend by PAGE_SIZE !
 */
int32_t map_page(page_dir_entry_t *vm, ewokos_addr_t virtual_addr,
             ewokos_addr_t physical, uint32_t permissions, uint32_t pte_attr) {
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    uint32_t root_index = PAGE_ROOT_INDEX(virtual_addr);
    uint32_t l3_index = PAGE_L3_INDEX(virtual_addr);

    if (vm[root_index].EntryType == 0) {
        l3_table = kalloc_page_table();
        if(l3_table == NULL)
            return -1;
        memset(l3_table, 0, PAGE_TABLE_SIZE);
        vm[root_index].NSTable = 1;
        vm[root_index].EntryType = TYPE_TABLE;
        vm[root_index].AF = 1;
        pte_set_address(&vm[root_index], (uint64_t)V2P(l3_table) >> PAGE_SHIFT);
    } else {
        l3_table = (page_table_entry_t*)P2V((ewokos_addr_t)pte_get_address(&vm[root_index]) << PAGE_SHIFT);
    }

    l3_table[l3_index].S2AP = permissions;
    pte_set_address(&l3_table[l3_index], (uint64_t)physical >> PAGE_SHIFT);
    set_pte_flags(&l3_table[l3_index], pte_attr);
    /* user-half entries are ASID-tagged (nG) so a switch needs no TLBI;
       the shared kernel half stays global */
    l3_table[l3_index].PTE_NG = (virtual_addr < KERNEL_BASE) ? 1 : 0;
    return 0;
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;

    uint32_t l1_index = PAGE_L1_INDEX(virtual_addr);
    uint32_t l2_index = PAGE_L2_INDEX(virtual_addr);
    uint32_t l3_index = PAGE_L3_INDEX(virtual_addr);
    /* if this page_dirEntry is not mapped before, map it to a new page table */
    if (vm[l1_index].EntryType == 0) {
        l2_table = kalloc_page_table();
        if(l2_table == NULL)
            return -1;
        memset(l2_table, 0, PAGE_TABLE_SIZE);
        vm[l1_index].NSTable = 1;
        vm[l1_index].EntryType = TYPE_TABLE;
        vm[l1_index].AF = 1;
        pte_set_address(&vm[l1_index], (uint64_t)V2P(l2_table) >> PAGE_SHIFT);
        // vm[l1_index].SH = STAGE2_SH_INNER_SHAREABLE;
        // vm[l1_index].MemAttr = MT_NORMAL;
    }else{
        l2_table = (page_table_entry_t*)P2V((ewokos_addr_t)pte_get_address(&vm[l1_index]) << PAGE_SHIFT);
    }

    if(l2_table[l2_index].EntryType == 0){
        l3_table = kalloc_page_table();
        if(l3_table == NULL)
            return -1;	
        memset(l3_table, 0, PAGE_TABLE_SIZE);
        l2_table[l2_index].NSTable = 1;
        l2_table[l2_index].EntryType = TYPE_TABLE;
        l2_table[l2_index].AF = 1;
        pte_set_address(&l2_table[l2_index], (uint64_t)V2P(l3_table) >> PAGE_SHIFT);
        // l2_table[l2_index].SH = STAGE2_SH_INNER_SHAREABLE;
        // l2_table[l2_index].MemAttr = MT_NORMAL;
    }else{
        l3_table = (page_table_entry_t*)P2V((ewokos_addr_t)pte_get_address(&l2_table[l2_index]) << PAGE_SHIFT);
    }

    l3_table[l3_index].S2AP = permissions;
    pte_set_address(&l3_table[l3_index], (uint64_t)physical >> PAGE_SHIFT);

    set_pte_flags(&l3_table[l3_index], pte_attr);
    l3_table[l3_index].PTE_NG = (virtual_addr < KERNEL_BASE) ? 1 : 0;
    return 0;
#endif
}

/* unmap_page clears the mapping for the given virtual address */
void unmap_page(page_dir_entry_t *vm, ewokos_addr_t virtual_addr) {
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    uint32_t root_index = PAGE_ROOT_INDEX(virtual_addr);
    uint32_t l3_index = PAGE_L3_INDEX(virtual_addr);

    if(vm[root_index].EntryType != 0){
        l3_table = (page_dir_entry_t*)P2V(pte_get_address(&vm[root_index]) << PAGE_SHIFT);
        l3_table[l3_index].EntryType = 0;
    }
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;

    uint32_t l1_index = PAGE_L1_INDEX(virtual_addr);
    uint32_t l2_index = PAGE_L2_INDEX(virtual_addr);
    uint32_t l3_index = PAGE_L3_INDEX(virtual_addr);

    if(vm[l1_index].EntryType != 0){
        l2_table = (page_dir_entry_t*)P2V(pte_get_address(&vm[l1_index]) << PAGE_SHIFT);
        if(l2_table[l2_index].EntryType != 0){
            l3_table = (page_dir_entry_t*)P2V(pte_get_address(&l2_table[l2_index]) << PAGE_SHIFT);
            l3_table[l3_index].EntryType = 0;	
        }
    }
#endif
}

/*
 * resolve_physical_address simulates the virtual memory hardware and maps the
 * given virtual address to physical address. This function can be used for
 * debugging if given virtual memory is constructed correctly.
 */
ewokos_addr_t resolve_phy_address(page_dir_entry_t *vm, ewokos_addr_t virtual) {
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    uint32_t root_index = PAGE_ROOT_INDEX(virtual);
    uint32_t l3_index = PAGE_L3_INDEX(virtual);

    if(vm[root_index].EntryType == 0)
        return 0;
    l3_table = (page_table_entry_t*)P2V(pte_get_address(&vm[root_index]) << PAGE_SHIFT);
    if(l3_table[l3_index].EntryType == 0)
        return 0;
    return ((ewokos_addr_t)pte_get_address(&l3_table[l3_index]) << PAGE_SHIFT) |
        (virtual & (PAGE_SIZE - 1));
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;
    uint32_t l1_index = PAGE_L1_INDEX(virtual);
    uint32_t l2_index = PAGE_L2_INDEX(virtual);
    uint32_t l3_index = PAGE_L3_INDEX(virtual);

    if(vm[l1_index].EntryType == 0)
        return 0;
    l2_table = (page_table_entry_t*)P2V(pte_get_address(&vm[l1_index]) << PAGE_SHIFT);
    if(l2_table[l2_index].EntryType == 0)
        return 0;
    l3_table = (page_table_entry_t*)P2V(pte_get_address(&l2_table[l2_index]) << PAGE_SHIFT);
    if(l3_table[l3_index].EntryType == 0)
        return 0;
    ewokos_addr_t phy =
        ((ewokos_addr_t)pte_get_address(&l3_table[l3_index]) << PAGE_SHIFT) |
        (virtual & (PAGE_SIZE - 1));
    return phy;
#endif
}

/*
get page entry(virtual addr) by virtual address
*/
page_table_entry_t* get_page_table_entry(page_dir_entry_t *vm, ewokos_addr_t virtual) {
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    uint32_t root_index = PAGE_ROOT_INDEX(virtual);
    uint32_t l3_index = PAGE_L3_INDEX(virtual);

    if(vm[root_index].EntryType == 0)
        return NULL;
    l3_table = (page_table_entry_t*)P2V(pte_get_address(&vm[root_index]) << PAGE_SHIFT);
    if(l3_table[l3_index].EntryType == 0)
        return NULL;
    return &l3_table[l3_index];
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;

    uint32_t l1_index = PAGE_L1_INDEX(virtual);
    uint32_t l2_index = PAGE_L2_INDEX(virtual);
    uint32_t l3_index = PAGE_L3_INDEX(virtual);

    if(vm[l1_index].EntryType == 0)
        return NULL;
    l2_table = (page_table_entry_t*)P2V(pte_get_address(&vm[l1_index]) << PAGE_SHIFT);
    if(l2_table[l2_index].EntryType == 0)
        return NULL;
    l3_table = (page_table_entry_t*)P2V(pte_get_address(&l2_table[l2_index]) << PAGE_SHIFT);
    if(l3_table[l3_index].EntryType == 0)
        return NULL;
    return &l3_table[l3_index];
#endif
}


/*
 * Strong override of the weak hook in mm/mmu.c (see its contract there):
 * walk the live page tables and retarget every leaf PTE mapping phy_from to
 * phy_to. Only the output address field is rewritten (pte_set_address keeps
 * every attribute bit), so permissions, memory type, nG and XN all survive.
 * The caller owes a TLB broadcast before the source page is recycled; this
 * walk itself does no cache maintenance - PTEs are inner-shareable cacheable
 * and the table walker snoops the D-cache.
 */
static int32_t retarget_leaf_pte(page_table_entry_t* pte, ewokos_addr_t va,
        ewokos_addr_t phy_from, ewokos_addr_t phy_to, int apply) {
    if(pte->EntryType != TYPE_PAGE)
        return 0;
    if((pte_get_address(pte) << PAGE_SHIFT) != phy_from)
        return 0;
    /* identity / direct-map aliases are physical windows, not references */
    if(va == phy_from || va == P2V(phy_from))
        return 0;
    if(apply)
        pte_set_address(pte, phy_to >> PAGE_SHIFT);
    return 1;
}

/* A block descriptor maps a whole run; a single page inside it cannot be
 * retargeted without splitting the block, so refuse the migration. */
static int block_covers_page(const page_table_entry_t* pte,
        ewokos_addr_t block_shift, ewokos_addr_t phy) {
    ewokos_addr_t base = pte_get_address(pte) << PAGE_SHIFT;
    ewokos_addr_t size = (ewokos_addr_t)1 << block_shift;
    return phy >= base && phy < base + size;
}

int32_t arch_retarget_ptes(page_dir_entry_t* vm, ewokos_addr_t phy_from,
        ewokos_addr_t phy_to, int apply) {
    int32_t count = 0;
    /* Process spaces share the kernel high-half root entries with kernel_vm
     * (arch_set_proc_vm); those tables are already walked there, so only the
     * private user half is walked per process instead of re-walking the whole
     * direct map. kernel_vm itself walks every root entry. */
    uint32_t root_end = (vm == _kernel_info.kernel_vm) ?
            PAGE_DIR_NUM : PAGE_ROOT_INDEX(KERNEL_BASE);
#ifdef PAGE_SIZE_64K
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_covers_page(&vm[i], PAGE_ROOT_SHIFT + PAGE_LEVEL_BITS, phy_from))
                return -1;
            continue;
        }
        page_table_entry_t* l3_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
            ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_ROOT_SHIFT) +
                ((ewokos_addr_t)k << PAGE_L3_SHIFT);
            count += retarget_leaf_pte(&l3_table[k], va, phy_from, phy_to, apply);
        }
    }
#else
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_covers_page(&vm[i], PAGE_L1_SHIFT + PAGE_LEVEL_BITS, phy_from))
                return -1;
            continue;
        }
        page_table_entry_t* l2_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t j = 0; j < PAGE_DIR_NUM; j++) {
            if(l2_table[j].EntryType == 0)
                continue;
            if(l2_table[j].EntryType == TYPE_BLOCK) {
                if(block_covers_page(&l2_table[j], PAGE_BLOCK_SHIFT, phy_from))
                    return -1;
                continue;
            }
            page_table_entry_t* l3_table =
                (page_table_entry_t*)P2V(pte_get_address(&l2_table[j]) << PAGE_SHIFT);
            for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
                ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_L1_SHIFT) +
                    ((ewokos_addr_t)j << PAGE_L2_SHIFT) +
                    ((ewokos_addr_t)k << PAGE_L3_SHIFT);
                count += retarget_leaf_pte(&l3_table[k], va, phy_from, phy_to, apply);
            }
        }
    }
#endif
    return count;
}

#define PM_BATCH_MAX 512
#define PM_HASH_SZ   1024u
typedef struct {
    ewokos_addr_t from;
    ewokos_addr_t to;
    uint8_t used;
} pm_slot_t;
static pm_slot_t _pm_slots[PM_HASH_SZ];

static inline uint32_t pm_hash(ewokos_addr_t pa) {
    return (uint32_t)((pa >> PAGE_SHIFT) * 2654435761u) & (PM_HASH_SZ - 1u);
}

static pm_slot_t* pm_find(ewokos_addr_t pa) {
    uint32_t idx = pm_hash(pa);
    for(uint32_t n = 0; n < PM_HASH_SZ; n++) {
        pm_slot_t* s = &_pm_slots[idx];
        if(!s->used)
            return NULL;
        if(s->from == pa)
            return s;
        idx = (idx + 1u) & (PM_HASH_SZ - 1u);
    }
    return NULL;
}

static int32_t retarget_leaf_pte_batch(page_table_entry_t* pte,
        ewokos_addr_t va, int apply) {
    if(pte->EntryType != TYPE_PAGE)
        return 0;
    ewokos_addr_t pa = pte_get_address(pte) << PAGE_SHIFT;
    pm_slot_t* s = pm_find(pa);
    if(s == NULL)
        return 0;
    /* identity / direct-map aliases are physical windows, not references */
    if(va == pa || va == P2V(pa))
        return 0;
    if(apply)
        pte_set_address(pte, s->to >> PAGE_SHIFT);
    return 1;
}

static int32_t block_covers_any(const page_table_entry_t* pte,
        ewokos_addr_t block_shift, const ewokos_addr_t* from, uint32_t count) {
    ewokos_addr_t base = pte_get_address(pte) << PAGE_SHIFT;
    ewokos_addr_t size = (ewokos_addr_t)1 << block_shift;
    ewokos_addr_t top = base + size;
    for(uint32_t i = 0; i < count; i++)
        if(from[i] >= base && from[i] < top)
            return 1;
    return 0;
}

int32_t arch_retarget_ptes_batch(page_dir_entry_t* vm,
        const ewokos_addr_t* from, const ewokos_addr_t* to,
        uint32_t count, int apply) {
    if(count == 0)
        return 0;
    if(count > PM_BATCH_MAX)
        return -1;
    memset(_pm_slots, 0, sizeof(_pm_slots));
    for(uint32_t i = 0; i < count; i++) {
        uint32_t idx = pm_hash(from[i]);
        while(_pm_slots[idx].used)
            idx = (idx + 1u) & (PM_HASH_SZ - 1u);
        _pm_slots[idx].used = 1;
        _pm_slots[idx].from = from[i];
        _pm_slots[idx].to = to[i];
    }
    int32_t hits = 0;
    uint32_t root_end = (vm == _kernel_info.kernel_vm) ?
            PAGE_DIR_NUM : PAGE_ROOT_INDEX(KERNEL_BASE);
#ifdef PAGE_SIZE_64K
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_covers_any(&vm[i], PAGE_ROOT_SHIFT + PAGE_LEVEL_BITS, from, count))
                return -1;
            continue;
        }
        page_table_entry_t* l3_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
            ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_ROOT_SHIFT) +
                ((ewokos_addr_t)k << PAGE_L3_SHIFT);
            hits += retarget_leaf_pte_batch(&l3_table[k], va, apply);
        }
    }
#else
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_covers_any(&vm[i], PAGE_L1_SHIFT + PAGE_LEVEL_BITS, from, count))
                return -1;
            continue;
        }
        page_table_entry_t* l2_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t j = 0; j < PAGE_DIR_NUM; j++) {
            if(l2_table[j].EntryType == 0)
                continue;
            if(l2_table[j].EntryType == TYPE_BLOCK) {
                if(block_covers_any(&l2_table[j], PAGE_BLOCK_SHIFT, from, count))
                    return -1;
                continue;
            }
            page_table_entry_t* l3_table =
                (page_table_entry_t*)P2V(pte_get_address(&l2_table[j]) << PAGE_SHIFT);
            for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
                ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_L1_SHIFT) +
                    ((ewokos_addr_t)j << PAGE_L2_SHIFT) +
                    ((ewokos_addr_t)k << PAGE_L3_SHIFT);
                hits += retarget_leaf_pte_batch(&l3_table[k], va, apply);
            }
        }
    }
#endif
    return hits;
}

/*
 * Strong override of the weak hook in mm/mmu.c (see its contract there):
 * invalidate every user leaf PTE whose output address falls inside the
 * physical run [phy_base, phy_base + phy_size). Only EntryType is cleared (the
 * same primitive unmap_page uses); the caller owes a flush_tlb() before the
 * pages are recycled. A block descriptor covering part of the run cannot be
 * revoked page-exactly, so the walk refuses (-1) rather than leave a stale
 * mapping over recycled pages. Identity / direct-map aliases are skipped.
 */
static int32_t unmap_leaf_pte_phy(page_table_entry_t* pte, ewokos_addr_t va,
        ewokos_addr_t phy_base, ewokos_addr_t phy_size) {
    if(pte->EntryType != TYPE_PAGE)
        return 0;
    ewokos_addr_t pa = pte_get_address(pte) << PAGE_SHIFT;
    if(pa < phy_base || pa >= phy_base + phy_size)
        return 0;
    if(va == pa || va == P2V(pa))
        return 0;
    pte->EntryType = 0;
    return 1;
}

static int block_overlaps_range(const page_table_entry_t* pte,
        ewokos_addr_t block_shift, ewokos_addr_t phy_base,
        ewokos_addr_t phy_size) {
    ewokos_addr_t base = pte_get_address(pte) << PAGE_SHIFT;
    ewokos_addr_t size = (ewokos_addr_t)1 << block_shift;
    return phy_base < base + size && base < phy_base + phy_size;
}

int32_t arch_unmap_ptes_phy(page_dir_entry_t* vm, ewokos_addr_t phy_base,
        ewokos_addr_t phy_size) {
    int32_t count = 0;
    /* Same root bound as arch_retarget_ptes: a process space shares the kernel
     * high-half root entries, so only its private user half is walked here. */
    uint32_t root_end = (vm == _kernel_info.kernel_vm) ?
            PAGE_DIR_NUM : PAGE_ROOT_INDEX(KERNEL_BASE);
#ifdef PAGE_SIZE_64K
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_overlaps_range(&vm[i], PAGE_ROOT_SHIFT + PAGE_LEVEL_BITS, phy_base, phy_size))
                return -1;
            continue;
        }
        page_table_entry_t* l3_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
            ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_ROOT_SHIFT) +
                ((ewokos_addr_t)k << PAGE_L3_SHIFT);
            count += unmap_leaf_pte_phy(&l3_table[k], va, phy_base, phy_size);
        }
    }
#else
    for(uint32_t i = 0; i < root_end; i++) {
        if(vm[i].EntryType == 0)
            continue;
        if(vm[i].EntryType == TYPE_BLOCK) {
            if(block_overlaps_range(&vm[i], PAGE_L1_SHIFT + PAGE_LEVEL_BITS, phy_base, phy_size))
                return -1;
            continue;
        }
        page_table_entry_t* l2_table =
            (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
        for(uint32_t j = 0; j < PAGE_DIR_NUM; j++) {
            if(l2_table[j].EntryType == 0)
                continue;
            if(l2_table[j].EntryType == TYPE_BLOCK) {
                if(block_overlaps_range(&l2_table[j], PAGE_BLOCK_SHIFT, phy_base, phy_size))
                    return -1;
                continue;
            }
            page_table_entry_t* l3_table =
                (page_table_entry_t*)P2V(pte_get_address(&l2_table[j]) << PAGE_SHIFT);
            for(uint32_t k = 0; k < PAGE_DIR_NUM; k++) {
                ewokos_addr_t va = ((ewokos_addr_t)i << PAGE_L1_SHIFT) +
                    ((ewokos_addr_t)j << PAGE_L2_SHIFT) +
                    ((ewokos_addr_t)k << PAGE_L3_SHIFT);
                count += unmap_leaf_pte_phy(&l3_table[k], va, phy_base, phy_size);
            }
        }
    }
#endif
    return count;
}

/*
 * Rewrite the memory attribute of the kernel direct-map alias (P2V(paddr))
 * of a single physical page, keeping its output address and permissions.
 * Used by the DMA layer to flip a page between WRBACK (general RAM) and
 * PTE_ATTR_SYS_DMA (NOCACHE on non-coherent boards) when it enters/leaves a
 * DMA allocation, so a DMA-owned page never keeps a cached alias. The caller
 * owes dcache_flush_range() before the WRBACK->NOCACHE transition (write back
 * stale dirty lines) and a flush_tlb() afterwards. Block descriptors covering
 * the page are left alone (the allocable direct map is built from leaf PTEs).
 */
void arch_set_direct_map_attr(ewokos_addr_t paddr, uint32_t pte_attr) {
    page_table_entry_t* pte =
        get_page_table_entry(_kernel_info.kernel_vm, P2V(paddr));
    if(pte == NULL || pte->EntryType != TYPE_PAGE)
        return;
    set_pte_flags(pte, pte_attr);
}

void free_page_tables(page_dir_entry_t *vm) {
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    uint32_t kernel_root_base = PAGE_ROOT_INDEX(KERNEL_BASE);

    for(uint32_t i = 0; i < kernel_root_base; i++){
        if(vm[i].EntryType != 0){
            l3_table = (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
            kfree_page_table(l3_table);
        }
    }
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;
    uint32_t kernel_l1_base = PAGE_ROOT_INDEX(KERNEL_BASE);

    /*
     * User address spaces share the kernel high-half root entries, so only free
     * the private user-half tables plus the small low DMA identity window.
     */
    for(uint32_t i = 0; i < kernel_l1_base; i++){
        if(vm[i].EntryType != 0){
            l2_table = (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
            for(uint32_t j = 0; j < PAGE_DIR_NUM; j++){
                if(l2_table[j].EntryType != 0){
                    l3_table = (page_table_entry_t*)P2V(pte_get_address(&l2_table[j]) << PAGE_SHIFT);
                    kfree_page_table(l3_table);
                }
            }
            kfree_page_table(l2_table);
        }
    }
#endif
}

void dump_page_tables(page_dir_entry_t *vm){
#ifdef PAGE_SIZE_64K
    page_table_entry_t *l3_table = 0;
    printf("\n");
    for(uint64_t i = 0; i < 4; i++){
        if(vm[i].NSTable){
            l3_table = (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
            printf("%08llx:%016llx\n",
                    (unsigned long long)(i << PAGE_ROOT_SHIFT),
                    (unsigned long long)(*(uint64_t*)&vm[i]));
            for(uint64_t k = 0; k < PAGE_DIR_NUM; k++) {
                if((uint64_t)l3_table[k].AF){
                    printf("\t%08llx:%016llx\n",
                            (unsigned long long)((i << PAGE_ROOT_SHIFT) + (k << PAGE_L3_SHIFT)),
                            (unsigned long long)(*(uint64_t*)&l3_table[k]));
                }
            }
        }
    }
#else
    page_table_entry_t *l2_table = 0;
    page_table_entry_t *l3_table = 0;
    printf("\n");
    for(uint64_t i = 0; i < 4; i++){
        if(vm[i].NSTable){
            l2_table = (page_table_entry_t*)P2V(pte_get_address(&vm[i]) << PAGE_SHIFT);
            printf("%08llx:%016llx\n",
                    (unsigned long long)(i << PAGE_L1_SHIFT),
                    (unsigned long long)(*(uint64_t*)&vm[i]));
            for(uint64_t j = 0; j < PAGE_DIR_NUM; j++){
                if(l2_table[j].EntryType == TYPE_BLOCK){
                    printf("\t%08llx:%016llx\n",
                            (unsigned long long)((i << PAGE_L1_SHIFT) + (j << PAGE_L2_SHIFT)),
                            (unsigned long long)(*(uint64_t*)&l2_table[j]));
                }
                else if(l2_table[j].NSTable){
                    l3_table = (page_table_entry_t*)P2V(pte_get_address(&l2_table[j]) << PAGE_SHIFT);
                    printf("\t%08llx:%016llx\n",
                            (unsigned long long)((i << PAGE_L1_SHIFT) + (j << PAGE_L2_SHIFT)),
                            (unsigned long long)(*(uint64_t*)&l2_table[j]));
                    for(uint64_t k = 0; k < PAGE_DIR_NUM; k++)
                        if((uint64_t)l3_table[k].AF){
                            printf("\t\t%08llx:%016llx\n",
                                    (unsigned long long)((i << PAGE_L1_SHIFT) + (j << PAGE_L2_SHIFT) + (k << PAGE_L3_SHIFT)),
                                    (unsigned long long)(*(uint64_t*)&l3_table[k]));
                        }
                }
            }
        }
    }
#endif
}

/*
 * Push a kernel-written buffer out to DRAM for a non-coherent peer (mailbox,
 * firmware): clean & invalidate by VA. Data only - no I-cache work here.
 */
inline void clear_cache(void *start, void *end) {
    uintptr_t addr = (uintptr_t)start;
    uintptr_t end_addr = (uintptr_t)end;
    
    // Align to the cache line size, typically 64 bytes.
    addr &= ~(64 - 1);

    // Flush the data cache with DC CIVAC.
    for (; addr < end_addr; addr += 64) {
        __asm volatile("dc civac, %0" :: "r"(addr));
    }

    __asm volatile("dsb sy");  // Data synchronization barrier
}
