#include <mm/kalloc.h>
#include <mm/dma.h>
#include <mm/kmalloc.h>
#include <kernel/kernel.h>
#include <kernel/core.h>
#include <mm/mmu.h>
#include <kernel/system.h>
#include <kernel/rcu.h>
#include <kernel/hw_info.h>
#include <kstring.h>
#include <kprintf.h>
#include <stddef.h>
#include <stdbool.h>

/* mcore_lock() is LDREX/STREX (__smp_lock), which is architecturally only
 * defined on Normal memory. Until init_kernel_vm() switches TTBR the kernel
 * runs on the boot page table whose sections have TEX=C=B=0, i.e.
 * Strongly-ordered memory; a STREX there never succeeds on Cortex-A7, so the
 * lock spins forever. That window is single-core with IRQs masked and the
 * first allocator user is map_page()->kalloc1k() while set_kernel_vm() is
 * still building the real tables - well before the first console output, so
 * the board hangs with a backlit black screen. Skip the locks until the real page dir
 * (kernel image mapped WB) is active; kalloc_locks_enable() is called right
 * after set_translation_table_base() in init_kernel_vm(). */
static int32_t _locks_enabled = 0;

void kalloc_locks_enable(void) {
    _locks_enabled = 1;
}

/* The page free list is global and is touched from process, syscall and IRQ
 * context on every core.  Callers do not uniformly hold kernel_lock (dma /
 * shm / kalloc_contig paths), so the list needs its own IRQ-save spinlock;
 * without it concurrent kalloc/kfree corrupt the next/prev pointers and a
 * later walk dereferences garbage (data abort in kalloc_contig). */
static int32_t _page_lock;
static inline uint32_t page_lock(void) {
    uint32_t f = __int_off();
    if(_locks_enabled)
        mcore_lock(&_page_lock);
    return f;
}
static inline void page_unlock(uint32_t f) {
    if(_locks_enabled)
        mcore_unlock(&_page_lock);
    __int_on(f);
}

/* The 1K chunk free list + split-page metadata are separate from the page
 * free list and were previously unlocked; concurrent kalloc1k/kfree1k on
 * multiple cores corrupt _free_list1k/free_mask. Use a distinct lock so the
 * nested kalloc_page()/kfree_page() (page_lock) calls cannot deadlock; the
 * consistent order is _1k_lock -> page_lock. */
static int32_t _1k_lock;
static inline uint32_t k1k_lock(void) {
    uint32_t f = __int_off();
    if(_locks_enabled)
        mcore_lock(&_1k_lock);
    return f;
}
static inline void k1k_unlock(uint32_t f) {
    if(_locks_enabled)
        mcore_unlock(&_1k_lock);
    __int_on(f);
}

pages_ref_t _pages_ref;

inline uint32_t page_ref_index(ewokos_addr_t paddr) {
    return ((paddr) - _pages_ref.phy_base) / PAGE_SIZE;
}

/*physical memory split to pages for paging mmu, managed by kalloc/kfree, phymem page state must be occupied or free*/

/*
 * _list of pages that are free to be allocated by kalloc. Each of the
 * list nodes are stored in the beginning of the actual page, because
 * the page is free and we can use it for our purposes.
 */
static __attribute__((__aligned__(PAGE_DIR_SIZE))) page_list_t *_free_list_page = 0;
/* Tail of the page free list. The list is partitioned
 * [general | shm-reserve | dma-reserve]: general pages are prepended (LIFO
 * head), reserve pages are kept toward the tail and handed out only as a
 * last resort (dma after shm), so general allocation consumes the head and
 * reaches the contiguity-critical ranges only when general RAM is exhausted. */
static page_list_t *_free_list_page_tail = 0;
static __attribute__((__aligned__(1024))) page_list_t *_free_list1k = 0;
static ewokos_addr_t _free_mem_size_page = 0;
/* Total general-RAM bytes ever handed to the page allocator inside the
 * allocable heap span. Firmware-reserved holes (UEFI non-usable regions,
 * bootinfo reservations, ramdisk/fb exclusions) are never appended, so they
 * are absent here while still lying inside total_usable_mem_size - reporters
 * use this to split "used" from "firmware reserved" honestly. */
static ewokos_addr_t _allocable_ram_size = 0;

/*
 * Physical-page occupancy bitmap mirroring the page free list,
 * indexed exactly like _pages_ref (page_ref_index over the allocable span).
 * bit == 1 means the page is handed out (or split for 1k chunks), or was
 * never added to the free list at all (reserved pools / firmware holes);
 * bit == 0 means it sits in the free list. The free list stays the source of
 * truth for kalloc_page()/kfree_page(); the bitmap only exists so contiguous-
 * run scans (kalloc_contig) and compaction can reason about physical
 * adjacency, which the unordered LIFO free list cannot express. Pages
 * outside the allocable span (kernel page-table pool, kmalloc) are not
 * tracked.
 */
static uint8_t* _page_busy = 0;
static uint32_t _page_busy_max = 0;

void kalloc_busy_init(uint32_t max_pages) {
    _page_busy_max = max_pages;
    _page_busy = (uint8_t*)kmalloc((max_pages + 7) / 8);
    /* Start ALL-BUSY: only pages actually appended to the free list
     * (kalloc_append/kfree_page clear their bit) may be claimed by contiguous
     * scans. Reserved pools and firmware holes inside the span are never
     * appended, so they must stay invisible to kalloc_contig - a zero-init
     * bitmap would advertise them as free runs and the unlink pass would
     * splice non-member pages, corrupting the free list. */
    if(_page_busy != NULL)
        memset(_page_busy, 0xff, (max_pages + 7) / 8);
}

static inline uint32_t busy_index(void* page) {
    return page_ref_index(V2P((ewokos_addr_t)page));
}

static inline int busy_test(uint32_t i) {
    if(i >= _page_busy_max)
        return 1;   /* out of span: treat as busy so contig scans skip it */
    return (_page_busy[i >> 3] >> (i & 7)) & 1;
}

static inline void busy_set(uint32_t i) {
    if(i >= _page_busy_max)
        return;
    _page_busy[i >> 3] |= (uint8_t)(1u << (i & 7));
}

static inline void busy_clear(uint32_t i) {
    if(i >= _page_busy_max)
        return;
    _page_busy[i >> 3] &= (uint8_t)~(1u << (i & 7));
}

static inline void busy_mark(void* page, int occupied) {
    if(_page_busy == NULL)
        return;
    uint32_t i = busy_index(page);
    if(i >= _page_busy_max)
        return;
    if(occupied)
        busy_set(i);
    else
        busy_clear(i);
}

static page_list_t *page_list_prepend(page_list_t *page_list, char *page_address);

/* Reserve ranges: physical spans kept for contiguous-run claimers, handed
 * out by general allocation only as a last resort. The LIFO free list is
 * consumed head-first and boot appends pages ascending, so the head is the
 * TOP of RAM - exactly where arch_relocate_dma_high() places the shm range.
 * Without protection every general allocation (page tables above all,
 * refs == 0 and unmovable) lands inside such a range and compaction can
 * never win a window there.
 *
 * The list is partitioned [general | shm-reserve | dma-reserve]. shm is
 * consumed before dma so that, under a near-full-RAM load, the DMA range
 * (the low sys_dma window) is touched last and its bottom stays free for a
 * direct contiguous claim - removing only shm from general would otherwise
 * push the allocation head down through the DMA range and litter it with
 * unmovable page tables. _dma_res_head marks the start of the dma segment
 * (a contiguous suffix); shm frees insert just before it, dma frees append
 * at the tail. */
static ewokos_addr_t _reserve_lo = 0;
static ewokos_addr_t _reserve_hi = 0;
static ewokos_addr_t _reserve2_lo = 0;
static ewokos_addr_t _reserve2_hi = 0;
static page_list_t *_dma_res_head = 0;
/* Boot populate appends general pages ascending (same layout the old
 * post-hoc partition walk produced); runtime frees prepend LIFO. */
static int _boot_append = 1;
static page_list_t *_gen_tail = 0;

/* Dedicated page-table pool (see kalloc_pt_pool_init below): free list of
 * carved pool pages plus a per-page ownership bitmap over the allocable
 * span, so kfree_page_table can route pool pages back to the pool. */
static page_list_t *_pt_free_list = 0;
static uint8_t* _page_pt = 0;

static inline int page_in_shm_reserve(ewokos_addr_t pa) {
    return _reserve_hi != 0 && pa >= _reserve_lo && pa < _reserve_hi;
}

static inline int page_in_dma_reserve(ewokos_addr_t pa) {
    return _reserve2_hi != 0 && pa >= _reserve2_lo && pa < _reserve2_hi;
}

/* Add a free page under page_lock, routed by the reserve partition:
 * general pages to the head (LIFO), shm-reserve pages ahead of the dma
 * segment, dma-reserve pages to the tail (consumed last). */
static void page_list_add_free(char *page_address) {
    page_list_t *page = (page_list_t *)page_address;
    ewokos_addr_t pa = V2P((ewokos_addr_t)page_address);
    if(page_in_dma_reserve(pa)) {
        page->next = NULL;
        page->prev = _free_list_page_tail;
        if(_free_list_page_tail != NULL)
            _free_list_page_tail->next = page;
        else
            _free_list_page = page;
        _free_list_page_tail = page;
        if(_dma_res_head == NULL)
            _dma_res_head = page;
    }
    else if(page_in_shm_reserve(pa)) {
        if(_dma_res_head != NULL) {
            /* insert at the end of the shm segment, just before dma */
            page->next = _dma_res_head;
            page->prev = _dma_res_head->prev;
            if(_dma_res_head->prev != NULL)
                _dma_res_head->prev->next = page;
            else
                _free_list_page = page;
            _dma_res_head->prev = page;
        }
        else {
            page->next = NULL;
            page->prev = _free_list_page_tail;
            if(_free_list_page_tail != NULL)
                _free_list_page_tail->next = page;
            else
                _free_list_page = page;
            _free_list_page_tail = page;
        }
    }
    else if(_boot_append) {
        /* Ascending boot append at the general segment's tail. The segment
         * stays ahead of shm/dma whatever order the ranges arrive in (the
         * low dma range is populated FIRST): splice after the last general
         * page, or at the list head when the general segment is empty. */
        if(_gen_tail != NULL) {
            page->next = _gen_tail->next;
            page->prev = _gen_tail;
            _gen_tail->next = page;
            if(page->next != NULL)
                page->next->prev = page;
            else
                _free_list_page_tail = page;
        }
        else {
            page->next = _free_list_page;
            page->prev = NULL;
            if(_free_list_page != NULL)
                _free_list_page->prev = page;
            else
                _free_list_page_tail = page;
            _free_list_page = page;
        }
        _gen_tail = page;
    }
    else {
        if(_free_list_page == NULL)
            _free_list_page_tail = page;
        _free_list_page = page_list_prepend(_free_list_page, page_address);
    }
}

/* Switch general frees from boot-time ascending append to LIFO prepend.
 * Called once after kalloc_arch() has populated the free list. */
void kalloc_boot_append_done(void) {
    _boot_append = 0;
    _gen_tail = 0;
}

#define KALLOC_1K_CHUNK_SIZE KB
#define KALLOC_1K_CHUNKS_PER_PAGE (PAGE_SIZE / KALLOC_1K_CHUNK_SIZE)
#define KALLOC_1K_META_BUCKETS 64

typedef struct SplitPageMeta {
    struct SplitPageMeta *next;
    ewokos_addr_t page_base;
    uint32_t free_mask;
    uint32_t free_count;
} split_page_meta_t;

static split_page_meta_t *_split_page_meta_buckets[KALLOC_1K_META_BUCKETS];
static split_page_meta_t *_split_page_meta_free = 0;

static uint32_t split_page_meta_hash(ewokos_addr_t page_base) {
    return (uint32_t)((page_base / PAGE_SIZE) & (KALLOC_1K_META_BUCKETS - 1));
}

static split_page_meta_t *split_page_meta_find(ewokos_addr_t page_base) {
    uint32_t bucket = split_page_meta_hash(page_base);
    split_page_meta_t *meta = _split_page_meta_buckets[bucket];

    while (meta != NULL) {
        if (meta->page_base == page_base)
            return meta;
        meta = meta->next;
    }
    return NULL;
}

static int split_page_meta_grow(void) {
    char *page = kalloc_page();
    uint32_t i;
    uint32_t num;

    if (page == NULL)
        return -1;

    num = PAGE_SIZE / sizeof(split_page_meta_t);
    for (i = 0; i < num; i++) {
        split_page_meta_t *meta =
            (split_page_meta_t *)(page + i * sizeof(split_page_meta_t));
        meta->next = _split_page_meta_free;
        _split_page_meta_free = meta;
    }
    return 0;
}

static split_page_meta_t *split_page_meta_alloc(ewokos_addr_t page_base) {
    split_page_meta_t *meta;
    uint32_t bucket;

    if (_split_page_meta_free == NULL && split_page_meta_grow() != 0)
        return NULL;

    meta = _split_page_meta_free;
    _split_page_meta_free = meta->next;

    meta->page_base = page_base;
    meta->free_mask = 0;
    meta->free_count = 0;

    bucket = split_page_meta_hash(page_base);
    meta->next = _split_page_meta_buckets[bucket];
    _split_page_meta_buckets[bucket] = meta;
    return meta;
}

static void split_page_meta_free(split_page_meta_t *meta) {
    uint32_t bucket = split_page_meta_hash(meta->page_base);
    split_page_meta_t **current = &_split_page_meta_buckets[bucket];

    while (*current != NULL) {
        if (*current == meta) {
            *current = meta->next;
            meta->next = _split_page_meta_free;
            _split_page_meta_free = meta;
            return;
        }
        current = &(*current)->next;
    }
}

static inline ewokos_addr_t kalloc1k_page_base(void *mem) {
    return ALIGN_DOWN((ewokos_addr_t)mem, PAGE_SIZE);
}

static inline uint32_t kalloc1k_chunk_index(void *mem) {
    return (uint32_t)(((ewokos_addr_t)mem - kalloc1k_page_base(mem)) / KALLOC_1K_CHUNK_SIZE);
}

static inline uint32_t kalloc1k_chunk_mask(uint32_t index) {
    return (uint32_t)(1u << index);
}

static inline uint32_t kalloc1k_full_mask(void) {
    if (KALLOC_1K_CHUNKS_PER_PAGE >= 32)
        return 0xffffffffu;
    return (uint32_t)((1u << KALLOC_1K_CHUNKS_PER_PAGE) - 1u);
}

static void kfree1k_link_only(void *mem) {
    _free_list1k = page_list_prepend(_free_list1k, mem);
}

static void kalloc1k_unlink_page_chunks(ewokos_addr_t page_base) {
    page_list_t **current = &_free_list1k;

    while (*current != NULL) {
        if (kalloc1k_page_base(*current) == page_base) {
            *current = (*current)->next;
            continue;
        }
        current = &(*current)->next;
    }
}

static int kalloc1k_split_page(void) {
    char *page = kalloc_page();
    split_page_meta_t *meta;
    uint32_t i;

    if (page == NULL)
        return -1;

    meta = split_page_meta_alloc((ewokos_addr_t)page);
    if (meta == NULL) {
        kfree_page(page);
        return -1;
    }

    meta->free_mask = kalloc1k_full_mask();
    meta->free_count = KALLOC_1K_CHUNKS_PER_PAGE;
    for (i = 0; i < KALLOC_1K_CHUNKS_PER_PAGE; i++)
        kfree1k_link_only(page + i * KALLOC_1K_CHUNK_SIZE);

    return 0;
}

/*
 * page_list_prepend adds the given page to the beginning of the page list
 * and returns the address of the new page list.
 */
static page_list_t *page_list_prepend(page_list_t *page_list, char *page_address) {
    page_list_t *page = (page_list_t *) page_address;
    page->next = page_list;
    page->prev = NULL;
    if(page_list != NULL)
        page_list->prev = page;
    return page;
}

void kalloc_reset(void) {
    uint32_t i;

    _free_list_page = 0;
    _free_list_page_tail = 0;
    _free_list1k = 0;
    _free_mem_size_page = 0;
    _allocable_ram_size = 0;
    _reserve_lo = 0;
    _reserve_hi = 0;
    _reserve2_lo = 0;
    _reserve2_hi = 0;
    _dma_res_head = 0;
    _boot_append = 1;
    _gen_tail = 0;
    _pt_free_list = 0;
    _page_pt = 0;
    _page_busy = 0;
    _page_busy_max = 0;
    _split_page_meta_free = 0;
    for (i = 0; i < KALLOC_1K_META_BUCKETS; i++)
        _split_page_meta_buckets[i] = 0;
}

/* kalloc_append adds the given address range to the free list. */
uint32_t kalloc_append(ewokos_addr_t start, ewokos_addr_t end) {
    char *start_address = (char *) ALIGN_UP(start, PAGE_SIZE);
    char *end_address = (char *) ALIGN_DOWN(end, PAGE_SIZE);
    char *current_page = 0;
    uint32_t num = 0;

    /* Firmware maps may contain fragments smaller than the kernel page size.
     * After alignment such a range is empty (or inverted), not a page run. */
    if(start_address >= end_address)
        return 0;

    /* add each page to the free list, routed by the reserve partition
     * (before kalloc_reserve_range runs everything is general) */
    for (current_page = start_address; current_page < end_address;
            current_page += PAGE_SIZE) {
        page_list_add_free(current_page);
        busy_mark(current_page, 0);
        num++;
    }
    _free_mem_size_page += (ewokos_addr_t)num * PAGE_SIZE;
    /* Count only the heap-span part: the early page-table pool appends
     * (kernel/allocable page dirs) belong to the kernel core, not general
     * RAM - either below allocable_phy_mem_base (prefix layout) or inside
     * the BSP kernel-core hole (reclaimed hand-off gap). Append ranges are
     * direct-map VAs; the span bounds are physical. */
    ewokos_addr_t lo = ALIGN_UP(_sys_info.allocable_phy_mem_base, PAGE_SIZE);
    ewokos_addr_t hi = ALIGN_DOWN(_sys_info.allocable_phy_mem_top, PAGE_SIZE);
    ewokos_addr_t ab = V2P((ewokos_addr_t)start_address);
    ewokos_addr_t at = V2P((ewokos_addr_t)end_address);
    if(ab < lo)
        ab = lo;
    if(at > hi)
        at = hi;
    ewokos_addr_t cb, ct;
    arch_kernel_core_range(&cb, &ct);
    if(ab < ct && at > cb)
        return num;
    if(at > ab)
        _allocable_ram_size += at - ab;
    return num;
}

/* Drop every page from the free lists without touching the allocable-RAM
 * counter or the occupancy bitmap. Used once at boot after the direct map
 * is built: the early page-table pool appends fed map_pages(), and leftover
 * pool pages must NOT stay available as general RAM (they hold live page
 * tables). kalloc_arch() re-adds only real free DRAM afterwards. */
void kalloc_free_list_reset(void) {
    _free_list_page = 0;
    _free_list_page_tail = 0;
    _dma_res_head = 0;
    _gen_tail = 0;
    _free_list1k = 0;
    _free_mem_size_page = 0;
}

/* kalloc allocates and returns a single available page. and removed from free list*/
inline void* kalloc_page() {
    void *result = 0;
    uint32_t f = page_lock();
    if (_free_list_page != 0) {
        result = _free_list_page;
        _free_list_page = _free_list_page->next;
        if(_free_list_page != NULL)
            _free_list_page->prev = NULL;
        else
            _free_list_page_tail = NULL;
        /* popped the dma-segment head: the suffix advances (or empties) */
        if((page_list_t*)result == _dma_res_head)
            _dma_res_head = _free_list_page;
    }
    if(result != 0) {
        _free_mem_size_page -= PAGE_SIZE;
        busy_mark(result, 1);
    }
    page_unlock(f);
    return result;
}

/* 1 when the bitmap tracks the page and says it sits in the free list */
static inline int page_is_free(void* page) {
    if(_page_busy == NULL)
        return 0;
    uint32_t i = busy_index(page);
    if(i >= _page_busy_max)
        return 0;
    return busy_test(i) == 0;
}

/* kfree adds the given page to the _page free list. */
inline void kfree_page(void *page) {
    /*
     * A page that already sits in the free list must not be linked a second
     * time. The first time it is handed out its owner overwrites the list
     * node, so when the list later reaches the second position it ends right
     * there: every free page behind it is lost while the counter still
     * reports it, and the page itself has been given to two owners.
     */
    uint32_t f = page_lock();
    if(page_is_free(page)) {
        page_unlock(f);
        return;
    }
    page_list_add_free(page);
    _free_mem_size_page += PAGE_SIZE;
    busy_mark(page, 0);
    page_unlock(f);
}

/* Register a reserve range and re-segregate the free list into
 * [general | shm-reserve | dma-reserve] under page_lock. last_resort == 0
 * registers the shm range (consumed first among reserves), == 1 the dma
 * range (consumed last). Called by dma_init / shm_init BEFORE kalloc_arch
 * populates the list, so boot appends route pages in place and no full-list
 * walk is needed (a 500K-page walk costs seconds under virtualization).
 * A post-boot call rebuilds the partition from both registered ranges, so
 * late registration stays correct. Membership and the busy bitmap are
 * untouched - only list order changes, so kalloc_contig's adjacency scans
 * see exactly the same free pages. lo/hi are absolute physical addresses;
 * hi == 0 disables that range. */
void kalloc_reserve_range(ewokos_addr_t lo, ewokos_addr_t hi, int last_resort) {
    uint32_t f = page_lock();
    if(last_resort) {
        _reserve2_lo = lo;
        _reserve2_hi = hi;
    }
    else {
        _reserve_lo = lo;
        _reserve_hi = hi;
    }
    if(_boot_append) {
        /* boot populate routes pages by the registered ranges as they are
         * appended - no partition walk needed (see page_list_add_free) */
        page_unlock(f);
        return;
    }
    page_list_t* gen_head = NULL; page_list_t* gen_tail = NULL;
    page_list_t* shm_head = NULL; page_list_t* shm_tail = NULL;
    page_list_t* dma_head = NULL; page_list_t* dma_tail = NULL;
    page_list_t* cur = _free_list_page;
    while(cur != NULL) {
        page_list_t* next = cur->next;
        ewokos_addr_t pa = V2P((ewokos_addr_t)cur);
        page_list_t** head;
        page_list_t** tail;
        if(page_in_dma_reserve(pa)) {
            head = &dma_head; tail = &dma_tail;
        }
        else if(page_in_shm_reserve(pa)) {
            head = &shm_head; tail = &shm_tail;
        }
        else {
            head = &gen_head; tail = &gen_tail;
        }
        cur->next = NULL;
        cur->prev = *tail;
        if(*tail != NULL)
            (*tail)->next = cur;
        else
            *head = cur;
        *tail = cur;
        cur = next;
    }
    /* concatenate general + shm + dma */
    _free_list_page = gen_head;
    page_list_t* tail = gen_tail;
    if(shm_head != NULL) {
        if(tail != NULL) {
            tail->next = shm_head;
            shm_head->prev = tail;
        }
        else {
            _free_list_page = shm_head;
            shm_head->prev = NULL;
        }
        tail = shm_tail;
    }
    if(dma_head != NULL) {
        if(tail != NULL) {
            tail->next = dma_head;
            dma_head->prev = tail;
        }
        else {
            _free_list_page = dma_head;
            dma_head->prev = NULL;
        }
        tail = dma_tail;
    }
    _free_list_page_tail = tail;
    _dma_res_head = dma_head;
    page_unlock(f);
}

/* ------------------------------------------------------------------ */
/* dedicated page-table pool                                           */
/* ------------------------------------------------------------------ */

/*
 * Page-table pages are unmovable by compaction: they are referenced through
 * parent TABLE descriptors, not leaf PTEs, so page_move / arch_retarget_ptes
 * cannot evacuate them (refs == 0). Under a near-full-RAM load the general
 * allocation head descends into the reserve ranges and interleaves tables
 * into every compaction window there. The reserve partition alone cannot
 * win: whichever range general allocation reaches first gets littered.
 *
 * The pool carves a fixed set of pages out of the general free-list head at
 * boot (top of RAM, outside both reserves once dma_init / shm_init have
 * partitioned the list) and serves every page-table allocation from it.
 * Pool pages stay permanently busy in the occupancy bitmap, so contiguous
 * scans and compaction destinations never see them. Ownership is tracked
 * per page in a bitmap so kfree_page_table can route pool pages back to the
 * pool and fallback pages to the general allocator.
 */

void kalloc_pt_pool_init(void) {
    /* Size for ~4x the leaf tables needed to direct-map the managed RAM
     * (ram_pages / PAGE_DIR_NUM leaves), with a floor for small boards:
     * sparse per-process user mappings multiply the leaf-table demand.
     * Size from _allocable_ram_size (real pages handed to the allocator,
     * already populated by kalloc_arch), NOT _pages_ref.max: that spans
     * firmware holes on discontiguous-DRAM boards, and a fixed /128
     * divisor silently assumes 4K pages / 512-entry tables - a 16K-page
     * board would carve 4x the intended ratio out of permanent RAM. */
    uint32_t ram_pages = (uint32_t)(_allocable_ram_size / PAGE_SIZE);
    uint32_t npages = ram_pages / PAGE_DIR_NUM * 4;
    if(npages < 128)
        npages = 128;
    _page_pt = (uint8_t*)kmalloc((_pages_ref.max + 7) / 8);
    if(_page_pt == NULL)
        return;   /* pool disabled: alloc falls back, free routes to general */
    memset(_page_pt, 0, (_pages_ref.max + 7) / 8);
    uint32_t f = page_lock();
    for(uint32_t i = 0; i < npages; i++) {
        /* head is general RAM: the reserves sit at the list tail */
        page_list_t* page = _free_list_page;
        if(page == NULL)
            break;
        _free_list_page = page->next;
        if(_free_list_page != NULL)
            _free_list_page->prev = NULL;
        else
            _free_list_page_tail = NULL;
        if(page == _dma_res_head)
            _dma_res_head = _free_list_page;
        _free_mem_size_page -= PAGE_SIZE;
        /* mark busy for the pool's lifetime: pool pages must never look
         * like a free contiguous run or a compaction destination */
        uint32_t idx = busy_index(page);
        busy_set(idx);
        if(idx < _page_busy_max)
            _page_pt[idx >> 3] |= (uint8_t)(1u << (idx & 7));
        page->next = _pt_free_list;
        page->prev = NULL;
        _pt_free_list = page;
    }
    page_unlock(f);
}

void* kalloc_page_table(void) {
    uint32_t f = page_lock();
    page_list_t* page = _pt_free_list;
    if(page != NULL)
        _pt_free_list = page->next;
    page_unlock(f);
    if(page != NULL)
        return page;
    /* pool exhausted: degrade to the general allocator (general first,
     * reserves last resort) rather than fail the mapping */
    return kalloc_page();
}

void kfree_page_table(void* page) {
    if(page == NULL)
        return;
    if(_page_pt != NULL) {
        uint32_t idx = busy_index(page);
        if(idx < _page_busy_max &&
                ((_page_pt[idx >> 3] >> (idx & 7)) & 1)) {
            uint32_t f = page_lock();
            _pt_free_list = page_list_prepend(_pt_free_list, page);
            page_unlock(f);
            return;
        }
    }
    kfree_page(page);
}

/* kalloc1k allocates 1k sized and aligned chuncks of memory. */
inline void* kalloc1k() {
    void *result = 0;
    split_page_meta_t *meta;
    uint32_t index;
    uint32_t f = k1k_lock();

    /*
     * If there is no 1K chunk available, split one page into PAGE_SIZE / 1K
     * chunks and track that page with lightweight metadata.
     */
    if (_free_list1k == 0 && kalloc1k_split_page() != 0) {
        k1k_unlock(f);
        return NULL;
    }

    if (_free_list1k != 0) {
        result = _free_list1k;
        _free_list1k = _free_list1k->next;

        meta = split_page_meta_find(kalloc1k_page_base(result));
        if (meta != NULL) {
            index = kalloc1k_chunk_index(result);
            if ((meta->free_mask & kalloc1k_chunk_mask(index)) != 0) {
                meta->free_mask &= ~kalloc1k_chunk_mask(index);
                if (meta->free_count > 0)
                    meta->free_count--;
            }
        }
    }
    k1k_unlock(f);
    return result;
}

/* kfree1k adds the given chunk to the 1k free list. */
inline void kfree1k(void *mem) {
    ewokos_addr_t page_base = kalloc1k_page_base(mem);
    uint32_t index = kalloc1k_chunk_index(mem);
    uint32_t mask = kalloc1k_chunk_mask(index);
    uint32_t f = k1k_lock();
    split_page_meta_t *meta = split_page_meta_find(page_base);

    if (meta == NULL) {
        kfree1k_link_only(mem);
        k1k_unlock(f);
        return;
    }

    if ((meta->free_mask & mask) != 0) {
        k1k_unlock(f);
        return;
    }

    meta->free_mask |= mask;
    meta->free_count++;
    kfree1k_link_only(mem);

    if (meta->free_count == KALLOC_1K_CHUNKS_PER_PAGE &&
            meta->free_mask == kalloc1k_full_mask()) {
        kalloc1k_unlink_page_chunks(page_base);
        split_page_meta_free(meta);
        kfree_page((void *)page_base);
    }
    k1k_unlock(f);
}

ewokos_addr_t get_free_mem_size(void) {
    /*
     * Keep the historical semantics: this reports the free capacity currently
     * available from the _page page list. 1K chunks split out for kalloc1k() are
     * intentionally not counted here, matching the previous implementation.
     */
    return _free_mem_size_page;
}

/* General-RAM bytes actually managed by the page allocator (heap span only).
 * total_usable_mem_size minus kernel core minus this = firmware-reserved
 * holes that can never be allocated and must not be reported as "used". */
ewokos_addr_t get_allocable_ram_size(void) {
    return _allocable_ram_size;
}

/* Free bytes held in split-page 1K chunks. A page split for kalloc1k() leaves
 * the whole-page free list (so get_free_mem_size() no longer sees it), but its
 * unallocated chunks are still usable memory. Sum free_count over the split
 * metadata so a reporter can compute the exact total free capacity as
 * get_free_mem_size() + get_free_1k_size(). */
ewokos_addr_t get_free_1k_size(void) {
    ewokos_addr_t ret = 0;
    for(uint32_t i = 0; i < KALLOC_1K_META_BUCKETS; i++) {
        for(split_page_meta_t* meta = _split_page_meta_buckets[i];
                meta != NULL; meta = meta->next)
            ret += (ewokos_addr_t)meta->free_count * KALLOC_1K_CHUNK_SIZE;
    }
    return ret;
}

/* ------------------------------------------------------------------ */
/* physically-contiguous page allocation (DMA backing)                  */
/* ------------------------------------------------------------------ */

/*
 * Claim npages physically-contiguous free pages inside [phy_lo, phy_hi)
 * (absolute physical addresses; phy_hi == 0 means no upper bound). Scans the
 * occupancy bitmap for a free run, then unlinks exactly those pages from the
 * LIFO free list in one pass. Returns the kernel direct-map VA of the run
 * base, or NULL when no run exists. The caller owns the pages (bitmap marked
 * busy); release them with kfree_contig().
 */
void* kalloc_contig(uint32_t npages, ewokos_addr_t phy_lo, ewokos_addr_t phy_hi) {
    if(npages == 0 || _page_busy == NULL || _pages_ref.refs == NULL)
        return NULL;
    /* The bitmap scan and the free-list unlink pass must be atomic against
     * kalloc_page()/kfree_page() (which hold page_lock): without this, a
     * concurrent pop/prepend corrupts the doubly linked list and the unlink
     * dereferences a garbage node->prev/next (data abort in kalloc_contig). */
    uint32_t f = page_lock();
    ewokos_addr_t base = _pages_ref.phy_base;
    ewokos_addr_t top = base + (ewokos_addr_t)_page_busy_max * PAGE_SIZE;
    /* The bitmap can span more than the direct-mapped allocable RAM; a run
     * above the mapped top would P2V to an unmapped VA and the unlink pass
     * would dereference garbage.  Clamp to the allocable span. */
    if(_sys_info.allocable_phy_mem_top != 0 &&
            _sys_info.allocable_phy_mem_top < top)
        top = _sys_info.allocable_phy_mem_top;
    if(phy_hi != 0 && phy_hi < top)
        top = phy_hi;
    /* round the lower bound UP so a run can never start below it */
    phy_lo = (phy_lo + PAGE_SIZE - 1) & ~((ewokos_addr_t)PAGE_SIZE - 1);
    if(phy_lo > base)
        base = phy_lo;
    if(top <= base) {
        page_unlock(f);
        return NULL;
    }
    uint32_t start_idx = (uint32_t)((base - _pages_ref.phy_base) / PAGE_SIZE);
    uint32_t limit_idx = (uint32_t)((top - _pages_ref.phy_base) / PAGE_SIZE);
    if(limit_idx < start_idx || limit_idx - start_idx < npages) {
        page_unlock(f);
        return NULL;
    }

    uint32_t run = 0;
    uint32_t start = 0;
    int found = 0;
    for(uint32_t i = start_idx; i < limit_idx; i++) {
        if(busy_test(i)) {
            run = 0;
        }
        else {
            run++;
            if(run == npages) {
                start = i - npages + 1;
                found = 1;
                break;
            }
        }
    }
    if(!found) {
        page_unlock(f);
        return NULL;
    }

    /* 'start' is an ABSOLUTE page index from _pages_ref.phy_base (the bitmap
     * origin), not from the raised 'base': reconstruct the run from the ref
     * origin or a phy_lo above it double-counts the offset and yields a wild
     * P2V. */
    ewokos_addr_t base_pa = _pages_ref.phy_base + (ewokos_addr_t)start * PAGE_SIZE;
    char* base_va = (char*)P2V(base_pa);

    /* Unlink the run in O(npages): the bitmap guarantees every page in the
     * run is a free-list member, and the list is doubly linked, so each node
     * is spliced out directly via its prev/next without scanning the list.
     * (A singly linked list forced a full O(free-pages) walk per allocation,
     * which dominated boot time once DMA drew contiguous runs from general
     * RAM.) The taken nodes are chained for the caller; busy bits flip below. */
    page_list_t* taken = NULL;
    for(uint32_t j = 0; j < npages; j++) {
        page_list_t* node = (page_list_t*)(base_va + (ewokos_addr_t)j * PAGE_SIZE);
        if(node == _dma_res_head)
            _dma_res_head = node->next;
        if(node->prev != NULL)
            node->prev->next = node->next;
        else
            _free_list_page = node->next;
        if(node->next != NULL)
            node->next->prev = node->prev;
        else
            _free_list_page_tail = node->prev;
        node->next = taken;
        node->prev = NULL;
        taken = node;
    }
    for(uint32_t j = 0; j < npages; j++)
        busy_set(start + j);
    _free_mem_size_page -= (ewokos_addr_t)npages * PAGE_SIZE;
    page_unlock(f);
    return base_va;
}

/* Return a contiguous run claimed by kalloc_contig() to the page allocator.
 * Cache-attribute maintenance is the DMA layer's job (see dma.c). */
void kfree_contig(void* base, uint32_t npages) {
    if(base == NULL)
        return;
    char* p = (char*)base;
    for(uint32_t j = 0; j < npages; j++)
        kfree_page(p + (ewokos_addr_t)j * PAGE_SIZE);
}

/* Pop a free page whose physical address lies outside [lo, hi) AND inside
 * the refcounted allocable span (page_move needs both ends tracked). Pages
 * that do not qualify are stashed and pushed back afterwards. Bounded scan:
 * if the first 64 pops are all unusable, give up (caller tries another run). */
static void* kalloc_page_outside(ewokos_addr_t lo, ewokos_addr_t hi) {
    void* stash[64];
    uint32_t ns = 0;
    void* ret = NULL;
    ewokos_addr_t rbase = _pages_ref.phy_base;
    ewokos_addr_t rtop = rbase + (ewokos_addr_t)_pages_ref.max * PAGE_SIZE;
    for(uint32_t t = 0; t < 64; t++) {
        void* p = kalloc_page();
        if(p == NULL)
            break;
        ewokos_addr_t pa = V2P((ewokos_addr_t)p);
        if((pa < lo || pa >= hi) && pa >= rbase && pa < rtop) {
            ret = p;
            break;
        }
        stash[ns++] = p;
    }
    for(uint32_t i = 0; i < ns; i++)
        kfree_page(stash[i]);
    return ret;
}

/* One rendezvous quantum's work budget in abstract units: a window
 * validation costs npages units, a page_move costs COMPACT_MOVE_WORK
 * (~60us measured on 16K pages vs ~0.1us per validation check). 32768
 * units bound a quantum to roughly 5-8ms of BKL hold / core park time.
 * The wrapper adds npages so a huge request still gets move room after
 * its (proportionally expensive) validation. */
#define COMPACT_MOVE_WORK 512
#define COMPACT_BATCH_PAGE_WORK 4
#define COMPACT_SCAN_WORK 32768
/* Liveness bound: other cores may refill evacuated holes between quanta,
 * so cap the retries and degrade to "no run" exactly like a rendezvous
 * timeout. 512 quanta move up to 32K pages - 8x a full 64MB window. */
#define COMPACT_MAX_QUANTA 512
/* Total work budget for the may_yield == 0 single pass. That path cannot
 * drop the BKL (secondary spinlock held), so the budget IS its hold-time
 * bound: a hopeless scan of a range littered with unmovable kernel pages
 * once walked ~61K windows under one 1.1s hold. The scan allowance caps
 * such a walk at a few quanta's worth; the move allowance still lets one
 * full-window evacuation (npages moves) complete, so a winnable request
 * is not degraded. Budget exhaustion returns NULL, exactly like a
 * rendezvous timeout or an exhausted range. */
#define COMPACT_SINGLE_SCAN_WORK (16 * COMPACT_SCAN_WORK)

/*
 * Contiguous allocation with compaction fallback inside [phy_lo, phy_hi)
 * (phy_hi == 0 means no upper bound). First try a direct free run; if none
 * exists, slide a npages-wide window over the range and evacuate every
 * occupied page that is a movable user leaf (refcount > 0 and not a live
 * DMA allocation / pinned) via page_move(), then claim the freed run.
 * Windows holding unmovable pages (page tables, shm runs, kernel
 * structures, DMA-owned storage) are skipped. Caller must hold the kernel
 * lock. On SMP every scan quantum runs inside an RCU expedited rendezvous:
 * all other cores are parked with their TLBs dropped and cannot allocate,
 * so each page_move is quiescent system-wide.
 *
 * The scan is restartable: 'cursor' remembers the window being examined and
 * 'work_left' bounds ONE quantum's total work in abstract units - every page
 * actually examined by validation costs 1 unit (most windows fail on their
 * first unmovable page, so charging a flat npages per window would starve
 * the scan) and every page_move attempt costs COMPACT_MOVE_WORK units,
 * failed destination draws included (they walk the free list). Both matter:
 * under a nearly-full arena a moves-only budget would let one quantum run
 * the whole O(range x npages) scan (measured: a 251ms BKL hold). A quantum
 * that spends its budget returns 0 with the cursor on the current window;
 * the next quantum revalidates it (pages already moved read as free) and
 * continues. Between quanta the caller drops the rendezvous AND the kernel
 * lock, so a large evacuation no longer stalls every other core for its
 * whole duration.
 * Returns 1 with *out set when a run was claimed, 0 when the budget ran
 * out (resume at cursor), -1 when the range is exhausted.
 */
/* Temporarily remove every free page of the window from the global free list.
 * During evacuation those pages would otherwise be the first pops from the
 * LIFO head, starving kalloc_page_outside(). Holding them as owned pages
 * (busy set, off the free list) keeps both allocators and the visibility to
 * other threads honest; the caller releases the list with kfree_page(). */
static void hold_free_pages_in_window(uint32_t start, uint32_t npages, void** held) {
    uint32_t f = page_lock();
    for(uint32_t j = 0; j < npages; j++) {
        uint32_t i = start + j;
        if(busy_test(i))
            continue;
        ewokos_addr_t pa = _pages_ref.phy_base + (ewokos_addr_t)i * PAGE_SIZE;
        page_list_t* node = (page_list_t*)P2V(pa);
        if(node == _dma_res_head)
            _dma_res_head = node->next;
        if(node->prev != NULL)
            node->prev->next = node->next;
        else
            _free_list_page = node->next;
        if(node->next != NULL)
            node->next->prev = node->prev;
        else
            _free_list_page_tail = node->prev;
        node->next = (page_list_t*)*held;
        node->prev = NULL;
        *held = node;
        busy_set(i);
        _free_mem_size_page -= PAGE_SIZE;
    }
    page_unlock(f);
}

static void release_held_pages(void* list) {
    while(list != NULL) {
        struct moved_src_node { struct moved_src_node* next; };
        struct moved_src_node* node = (struct moved_src_node*)list;
        list = node->next;
        kfree_page(node);
    }
}

static ewokos_addr_t _compact_batch_from[PAGE_MOVE_BATCH_MAX];
static ewokos_addr_t _compact_batch_to[PAGE_MOVE_BATCH_MAX];
static void* _compact_batch_dest[PAGE_MOVE_BATCH_MAX];

static int kalloc_contig_compact_scan(uint32_t npages, ewokos_addr_t phy_lo,
        ewokos_addr_t phy_hi, uint32_t* cursor, uint32_t* work_left, void** out) {
    if(npages == 0 || _page_busy == NULL || _pages_ref.refs == NULL)
        return -1;
    ewokos_addr_t base = _pages_ref.phy_base;
    ewokos_addr_t top = base + (ewokos_addr_t)_page_busy_max * PAGE_SIZE;
    /* The bitmap can span more than the direct-mapped allocable RAM; a run
     * above the mapped top would P2V to an unmapped VA and the unlink pass
     * would dereference garbage.  Clamp to the allocable span. */
    if(_sys_info.allocable_phy_mem_top != 0 &&
            _sys_info.allocable_phy_mem_top < top)
        top = _sys_info.allocable_phy_mem_top;
    if(phy_hi != 0 && phy_hi < top)
        top = phy_hi;
    phy_lo = (phy_lo + PAGE_SIZE - 1) & ~((ewokos_addr_t)PAGE_SIZE - 1);
    if(phy_lo > base)
        base = phy_lo;
    if(top <= base)
        return -1;
    uint32_t start_idx = (uint32_t)((base - _pages_ref.phy_base) / PAGE_SIZE);
    uint32_t limit_idx = (uint32_t)((top - _pages_ref.phy_base) / PAGE_SIZE);
    if(limit_idx < start_idx || limit_idx - start_idx < npages)
        return -1;
    if(*cursor < start_idx)
        *cursor = start_idx;

    for(uint32_t start = *cursor; start + npages <= limit_idx; start++) {
        *cursor = start;
        int ok = 1;
        for(uint32_t j = 0; j < npages; j++) {
            /* Charge every page actually examined. The wrapper's budget
             * (COMPACT_SCAN_WORK + npages) lets a fresh quantum always
             * validate at least one whole window, so the cursor advances. */
            if(*work_left == 0)
                return 0;
            (*work_left)--;
            uint32_t i = start + j;
            if(!busy_test(i))
                continue;
            ewokos_addr_t pa = _pages_ref.phy_base + (ewokos_addr_t)i * PAGE_SIZE;
            if(_pages_ref.refs[i] == 0 ||
                    !dma_page_movable(pa) || !phy_contig_page_movable(pa) ||
                    !shm_page_movable(pa)) {
                ok = 0;
                break;
            }
        }
        if(!ok)
            continue;

        /* indices are absolute from _pages_ref.phy_base (bitmap origin); the
         * raised 'base' is only a scan bound, never the address origin. */
        ewokos_addr_t win_lo = _pages_ref.phy_base + (ewokos_addr_t)start * PAGE_SIZE;
        ewokos_addr_t win_hi = win_lo + (ewokos_addr_t)npages * PAGE_SIZE;
        struct moved_src_node { struct moved_src_node* next; };
        struct moved_src_node* moved_src_list = NULL;
        void* held_list = NULL;
        hold_free_pages_in_window(start, npages, &held_list);
        int fail = 0;
        uint32_t j = 0;
        while(j < npages) {
            /* Free pages (original or already evacuated) are refs == 0 and
             * were held off the free list above; only occupied pages move. */
            while(j < npages && _pages_ref.refs[start + j] == 0)
                j++;
            if(j >= npages)
                break;
            if(*work_left < COMPACT_MOVE_WORK + COMPACT_BATCH_PAGE_WORK) {
                release_held_pages(held_list);
                release_held_pages(moved_src_list);
                return 0;
            }
            uint32_t afford = (*work_left - COMPACT_MOVE_WORK) / COMPACT_BATCH_PAGE_WORK;
            uint32_t want = afford < PAGE_MOVE_BATCH_MAX ? afford : PAGE_MOVE_BATCH_MAX;
            uint32_t count = 0;
            while(j < npages && count < want) {
                uint32_t i = start + j;
                j++;
                if(_pages_ref.refs[i] == 0)
                    continue;
                ewokos_addr_t pa = _pages_ref.phy_base + (ewokos_addr_t)i * PAGE_SIZE;
                void* pb = kalloc_page_outside(win_lo, win_hi);
                if(pb == NULL) {
                    fail = 1;
                    break;
                }
                ewokos_addr_t pbpa = V2P((ewokos_addr_t)pb);
                _compact_batch_from[count] = pa;
                _compact_batch_to[count] = pbpa;
                _compact_batch_dest[count] = pb;
                count++;
            }
            if(fail || count == 0) {
                for(uint32_t k = 0; k < count; k++)
                    kfree_page(_compact_batch_dest[k]);
                if(fail)
                    break;
                continue;
            }
            *work_left -= COMPACT_MOVE_WORK + count * COMPACT_BATCH_PAGE_WORK;
            if(page_move_batch(_compact_batch_from, _compact_batch_to, count) < 0) {
                for(uint32_t k = 0; k < count; k++)
                    kfree_page(_compact_batch_dest[k]);
                fail = 1;
                break;
            }
            /* Keep the evacuated source pages off the LIFO free list until
             * the whole window is free. */
            for(uint32_t k = 0; k < count; k++) {
                struct moved_src_node* node =
                    (struct moved_src_node*)P2V(_compact_batch_from[k]);
                node->next = moved_src_list;
                moved_src_list = node;
            }
        }
        release_held_pages(held_list);
        release_held_pages(moved_src_list);
        if(fail)
            continue;
        void* p = kalloc_contig(npages, phy_lo, phy_hi);
        if(p != NULL) {
            *out = p;
            return 1;
        }
    }
    return -1;
}

void* kalloc_contig_compact(uint32_t npages, ewokos_addr_t phy_lo,
        ewokos_addr_t phy_hi, int may_yield) {
    void* p = kalloc_contig(npages, phy_lo, phy_hi);
    if(p != NULL)
        return p;
    /* Compaction only shuffles pages; it cannot conjure a run when even the
     * total free pool is smaller than the request. Fail fast instead of
     * spending hundreds of quanta scanning an impossible request. */
    if(get_free_mem_size() < (ewokos_addr_t)npages * PAGE_SIZE)
        return NULL;
    /*
     * page_move needs every core quiescent: no concurrent alloc/free and no
     * stale TLB walk of a retargeted page. The expedited rendezvous parks
     * all other cores at safe points with their TLBs dropped; on timeout it
     * fails and compaction degrades to the old "no free run" answer.
     */
    if(!may_yield || get_cpu_cores() <= 1) {
        /* may_yield == 0: the caller holds a secondary spinlock across this
         * call (shm_phys_alloc under _shm_spin). Dropping the BKL between
         * quanta would invert the lock order - another core could take the
         * BKL and spin on that secondary lock while this core needs the BKL
         * to finish and release it: deadlock. Run one bounded pass instead
         * (COMPACT_SINGLE_SCAN_WORK scan units + room for npages moves).
         * UP: no other core to park and the BKL is a no-op, same single
         * pass. The rendezvous is still mandatory on SMP: page_move only
         * flushes the local TLB, so without parked cores a retargeted page
         * could be recycled under another core's stale translation.
         * begin/end drop and retake the BKL around the ack wait while the
         * secondary lock stays held - participants park at the gate without
         * ever needing it, so no inversion arises. */
        bool parked = false;
        if(get_cpu_cores() > 1) {
            if(!rcu_expedite_begin())
                return NULL;
            parked = true;
        }
        uint32_t cursor = 0;
        uint32_t work_left = COMPACT_SINGLE_SCAN_WORK + npages * COMPACT_MOVE_WORK;
        void* out = NULL;
        int r = kalloc_contig_compact_scan(npages, phy_lo, phy_hi,
                &cursor, &work_left, &out);
        if(parked)
            rcu_expedite_end();
        return (r == 1) ? out : NULL;
    }
    uint32_t cursor = 0;
    for(uint32_t q = 0; q < COMPACT_MAX_QUANTA; q++) {
        if(!rcu_expedite_begin())
            return NULL;
        uint32_t work_left = COMPACT_SCAN_WORK + npages;
        void* out = NULL;
        int r = kalloc_contig_compact_scan(npages, phy_lo, phy_hi,
                &cursor, &work_left, &out);
        rcu_expedite_end();
        if(r == 1)
            return out;
        if(r < 0)
            return NULL;
        /* Budget spent mid-scan: let the parked cores resume and the BKL
         * spinners (and this core's pending IRQs, on the next hold) run
         * before opening the next quantum. The allocator free list has its
         * own IRQ-save lock, and the scan revalidates every window under a
         * fresh rendezvous, so nothing is assumed stable across the gap.
         * The hold-site tag rides along for SYS_KLOCK_STATS attribution. */
        uint32_t site = kernel_lock_site_get();
        kernel_unlock();
        kernel_lock();
        kernel_lock_site(site);
    }
    return NULL;
}
