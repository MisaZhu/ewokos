#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/trunkmem.h>
#include <mm/mmu.h>
#include <kernel/kernel.h>
#include <kernel/core.h>
#include <kernel/system.h>
#include <kstring.h>
#include <kprintf.h>
#include <stddef.h>

/* The kmalloc trunks are global and are malloc/freed from process, syscall
 * and IRQ context on every core without a uniform outer lock; protect the
 * free-list manipulation with an IRQ-save spinlock (distinct from the page
 * allocator lock; trunk expand/shrink take the page lock, not this one). */
static int32_t _km_lock;
static inline uint32_t km_lock(void) {
    uint32_t f = __int_off();
    mcore_lock(&_km_lock);
    return f;
}
static inline void km_unlock(uint32_t f) {
    mcore_unlock(&_km_lock);
    __int_on(f);
}

/*
 * kmalloc runs two trunks:
 *
 * Bootstrap [KMALLOC_BOOT_BASE, KMALLOC_BOOT_END): the ONLY physically
 * reserved kmalloc region, identity-mapped at boot. It serves every early
 * allocation - including the page allocator's own metadata (refs + bitmap) -
 * before kalloc_arch() has populated the free list, so it can never draw
 * pages itself.
 *
 * Main window [KMALLOC_BASE, KMALLOC_END): a pure VA cap (max 512MB) above
 * the allocable direct map, NOT a reservation - same philosophy as the
 * dma/shm ranges. Pages are claimed from general RAM on demand (kalloc_page
 * + map_page, the kmalloc_vm pattern) and returned on tail shrink. kalloc'd
 * kernel pages have refs == 0, so page_move compaction never migrates them
 * and trunk pointers stay stable. Activated by kmalloc_page_mode_enable()
 * once the page allocator is fully up; kfree routes by address range.
 */
static malloc_t _kmalloc_boot;
static ewokos_addr_t _km_boot_mem_tail;
static int32_t _km_boot_ready = 0;

static malloc_t _kmalloc;
static ewokos_addr_t _kmalloc_mem_tail;
static int32_t _km_page_mode = 0;

/* bootstrap trunk: fixed identity-mapped carve-out */
static void km_boot_shrink(void* arg, int32_t pages) {
    (void)arg;
    _km_boot_mem_tail -= pages * PAGE_SIZE;
}

static int32_t km_boot_expand(void* arg, int32_t pages) {
    (void)arg;
    ewokos_addr_t to = _km_boot_mem_tail + (pages * PAGE_SIZE);
    if(to > KMALLOC_BOOT_END) //over flow
        return -1;
    _km_boot_mem_tail = to;
    return 0;
}

static void* km_boot_get_mem_tail(void* arg) {
    (void)arg;
    return (void*)_km_boot_mem_tail;
}

static void* km_boot_get_mem_top(void* arg) {
    (void)arg;
    return (void*)KMALLOC_BOOT_END;
}

/* main trunk: return tail pages to the page allocator. Per page: resolve,
 * unmap the kernel alias, drop process aliases (arch_sync_kmalloc), flush,
 * then recycle - a page must never re-enter the free list while any VM
 * still maps it. */
static void km_shrink(void* arg, int32_t pages) {
    (void)arg;
    for(int32_t i = 0; i < pages; i++) {
        ewokos_addr_t va = _kmalloc_mem_tail - PAGE_SIZE;
        ewokos_addr_t phy = resolve_phy_address(_kernel_info.kernel_vm, va);
        unmap_page(_kernel_info.kernel_vm, va);
        arch_sync_kmalloc(va, 1, 0);
        flush_tlb();
        kfree_page((void*)P2V(phy));
        _kmalloc_mem_tail = va;
    }
    _sys_info.kmalloc_size = _kmalloc_mem_tail - KMALLOC_BASE;
}

/* main trunk: claim general-RAM pages and map them at the window tail.
 * trunk_malloc writes the new block header right after expand returns, so
 * every page must be mapped and zeroed before the tail moves. */
static int32_t km_expand(void* arg, int32_t pages) {
    (void)arg;
    if(!_km_page_mode)
        return -1;
    ewokos_addr_t old_tail = _kmalloc_mem_tail;
    ewokos_addr_t to = old_tail + (pages * PAGE_SIZE);
    if(to > KMALLOC_END) //window cap
        return -1;

    ewokos_addr_t va = old_tail;
    for(int32_t i = 0; i < pages; i++) {
        void* page = kalloc_page();
        if(page == NULL)
            goto fail;
        memset(page, 0, PAGE_SIZE);
        if(map_page(_kernel_info.kernel_vm, va, V2P(page),
                AP_RW_D, PTE_ATTR_WRBACK) != 0) {
            kfree_page(page);
            goto fail;
        }
        va += PAGE_SIZE;
    }
    flush_tlb();
    _kmalloc_mem_tail = to;
    _sys_info.kmalloc_size = to - KMALLOC_BASE;
    arch_sync_kmalloc(old_tail, pages, 1);
    return 0;

fail:
    /* rollback: no process sync happened yet, only kernel aliases exist */
    while(va > old_tail) {
        va -= PAGE_SIZE;
        ewokos_addr_t phy = resolve_phy_address(_kernel_info.kernel_vm, va);
        unmap_page(_kernel_info.kernel_vm, va);
        kfree_page((void*)P2V(phy));
    }
    flush_tlb();
    return -1;
}

static void* km_get_mem_tail(void* arg) {
    (void)arg;
    return (void*)_kmalloc_mem_tail;
}

/* backed tail only: trunk_free_size must count real free blocks, never the
 * unbacked window span (sysinfo: kmalloc_size = backed bytes, kfree = free
 * blocks, so used = kmalloc_size - kfree stays exact). */
static void* km_get_mem_top(void* arg) {
    (void)arg;
    return (void*)_kmalloc_mem_tail;
}

void kmalloc_init() {
    /* the bootstrap trunk survives the second (post-config) init: early
       allocations - page allocator metadata included - live in it forever */
    if(!_km_boot_ready) {
        memset(&_kmalloc_boot, 0, sizeof(malloc_t));
        _km_boot_mem_tail = KMALLOC_BOOT_BASE;
        _kmalloc_boot.expand = km_boot_expand;
        _kmalloc_boot.shrink = km_boot_shrink;
        _kmalloc_boot.get_mem_tail = km_boot_get_mem_tail;
        _kmalloc_boot.get_mem_top = km_boot_get_mem_top;
        _kmalloc_boot.arg = NULL;
        _km_boot_ready = 1;
    }

    memset(&_kmalloc, 0, sizeof(malloc_t));
    _kmalloc_mem_tail = KMALLOC_BASE;
    _kmalloc.expand = km_expand;
    _kmalloc.shrink = km_shrink;
    _kmalloc.get_mem_tail = km_get_mem_tail;
    _kmalloc.get_mem_top = km_get_mem_top;
    _kmalloc.arg = NULL;
    _sys_info.kmalloc_size = 0;
}

/* called once after kalloc_arch(): the free list is fully populated (and
 * the page-table pool pages are long consumed), so kmalloc may now claim
 * general-RAM pages for its main window. */
void kmalloc_page_mode_enable(void) {
    _km_page_mode = 1;
}

ewokos_addr_t kmalloc_backed_end(void) {
    return _kmalloc_mem_tail;
}

void *kmalloc(uint32_t size) {
    malloc_t* m = _km_page_mode ? &_kmalloc : &_kmalloc_boot;
    uint32_t f = km_lock();
    void *ret = trunk_malloc(m, size);
    km_unlock(f);
    if(ret == 0) {
        printf("Panic: km_alloc failed! (for %d)\n", size);
    }
    return ret;
}

void *kcalloc(uint32_t nmemb, uint32_t size) {
    /* nmemb * size must not wrap into a short block the caller overruns */
    if(nmemb == 0 || size == 0 || nmemb > 0xffffffffU / size)
        return NULL;
    void* ret = kmalloc(nmemb * size);
    if(ret != NULL)
        memset(ret, 0, nmemb*size);
    return ret;
}

void kfree(void* p) {
    if(p == 0)
        return;
    ewokos_addr_t a = (ewokos_addr_t)p;
    uint32_t f = km_lock();
    if(a >= KMALLOC_BOOT_BASE && a < KMALLOC_BOOT_END)
        trunk_free(&_kmalloc_boot, (char*)p);
    else
        trunk_free(&_kmalloc, (char*)p);
    km_unlock(f);
}

uint32_t  kmalloc_free_size(void) {
    return trunk_free_size(&_kmalloc);
}