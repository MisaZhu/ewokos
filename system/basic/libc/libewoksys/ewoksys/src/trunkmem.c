#include <stddef.h>
#include <string.h>
#include <pthread.h>
#include <sched.h>
#include <ewoksys/ewokdef.h>
#include <ewoksys/proc.h>
#include <ewoksys/trunkmem.h>

#ifdef __cplusplus
extern "C" {
#endif
/*
malloc for memory trunk management
*/

/*
 * Heap lock.
 *
 * malloc()/free() take this lock on every single call. It used to be a
 * pthread_mutex, which on EwokOS is backed by a kernel semaphore: each
 * lock/unlock pair cost two syscalls (SYS_SEMAPHORE_TRY_ENTER then
 * SYS_SEMAPHORE_QUIT). Allocation-heavy workloads therefore spent nearly
 * all their time trapping into the kernel -- e.g. litehtml building the
 * per-element CSS property std::map (a red-black tree that news/deletes one
 * node per property) pinned a core at 100% and froze xBrowser for tens of
 * seconds while loading a CSS-heavy page such as cleanpng.com.
 *
 * The guarded regions below are short and never block, so an uncontended
 * userspace atomic test-and-set is sufficient and costs no syscall.
 * Contention is rare (only the network worker allocates beside the main
 * render thread); when it does happen we spin briefly and then sched_yield(),
 * so a preempted holder can run instead of the waiter burning CPU.
 *
 * m->lock is a pthread_mutex_t, i.e. an int32_t; the heap struct is
 * zero-initialised (static + memset in compat_heap_init), so the spin flag
 * starts at 0 == unlocked and needs no lazy init.
 */
#define TRUNK_SPIN_YIELD_THRESHOLD 64

static inline void trunk_lock_heap(malloc_t* m) {
    volatile int32_t* lock;
    int spins = 0;

    if(m == NULL)
        return;

    lock = (volatile int32_t*)&m->lock;
    while(__sync_lock_test_and_set(lock, 1)) {
        if(++spins >= TRUNK_SPIN_YIELD_THRESHOLD) {
            spins = 0;
            sched_yield();
        }
    }
}

static inline void trunk_unlock_heap(malloc_t* m) {
    if(m == NULL)
        return;

    __sync_lock_release((volatile int32_t*)&m->lock);
}

static inline ewokos_addr_t trunk_heap_end(malloc_t* m) {
    if(m == NULL || m->get_mem_tail == NULL)
        return 0;
    return (ewokos_addr_t)m->get_mem_tail(m->arg);
}

static inline int trunk_ptr_aligned(const void* p) {
    return ((((ewokos_addr_t)p) & (sizeof(void*) - 1)) == 0);
}

static inline int trunk_ptr_in_heap(mem_block_t* head, ewokos_addr_t heap_end, const void* p) {
    ewokos_addr_t addr;
    if(head == NULL || p == NULL || heap_end == 0)
        return 0;
    addr = (ewokos_addr_t)p;
    return addr >= (ewokos_addr_t)head && addr < heap_end;
}

static int trunk_block_sane(mem_block_t* head, ewokos_addr_t heap_end,
        mem_block_t* prev, mem_block_t* block) {
    ewokos_addr_t block_addr;
    ewokos_addr_t mem_addr;
    ewokos_addr_t block_end;

    if(block == NULL)
        return 0;
    if(!trunk_ptr_in_heap(head, heap_end, block) || !trunk_ptr_aligned(block))
        return 0;

    block_addr = (ewokos_addr_t)block;
    mem_addr = (ewokos_addr_t)block->mem;
    if(mem_addr != (block_addr + sizeof(mem_block_t)))
        return 0;
    if(mem_addr > heap_end)
        return 0;

    block_end = mem_addr + block->size;
    if(block_end < mem_addr || block_end > heap_end)
        return 0;

    if(block->prev != prev)
        return 0;
    if(prev != NULL && prev->next != block)
        return 0;

    if(block->next != NULL) {
        ewokos_addr_t next_addr = (ewokos_addr_t)block->next;
        if(!trunk_ptr_in_heap(head, heap_end, block->next) || !trunk_ptr_aligned(block->next))
            return 0;
        if(next_addr <= block_addr || next_addr < block_end)
            return 0;
        if(block->next->prev != block)
            return 0;
    }

    return 1;
}

/* Free blocks chain through two pointers stored at the start of their (dead)
 * payload, so every allocation must be large enough to hold them. */
#define TRUNK_FREE_LINK_BYTES (2 * (uint32_t)sizeof(mem_block_t*))

static inline mem_block_t** fl_next_slot(mem_block_t* b) {
    return (mem_block_t**)(void*)b->mem;
}

static inline mem_block_t** fl_prev_slot(mem_block_t* b) {
    return (mem_block_t**)(void*)(b->mem + sizeof(mem_block_t*));
}

/* Class of a block, from its size: floor(log2(size)) - TRUNK_FREE_MIN_BITS,
 * clamped to the valid range. Class 0 also absorbs anything smaller than the
 * minimum allocation, and the top class is open-ended. Sizes are address-width
 * (63-bit payloads exist on aarch64), hence clzll. */
static inline int trunk_block_class(ewokos_addr_t size) {
    int c;
    if(size < (1u << TRUNK_FREE_MIN_BITS))
        return 0;
    c = (int)(63 - __builtin_clzll(size)) - TRUNK_FREE_MIN_BITS;
    if(c >= TRUNK_FREE_CLASSES)
        c = TRUNK_FREE_CLASSES - 1;
    return c;
}

/* Lowest class in which EVERY block is >= size, so its head can be taken with
 * no size check at all. That is what makes trunk_malloc O(1): it never has to
 * search a class for a block that fits. */
static inline int trunk_request_class(ewokos_addr_t size) {
    int c;
    if(size <= (1u << TRUNK_FREE_MIN_BITS))
        return 0;
    c = (int)(64 - __builtin_clzll(size - 1)) - TRUNK_FREE_MIN_BITS; /* ceil(log2) */
    if(c >= TRUNK_FREE_CLASSES)
        c = TRUNK_FREE_CLASSES - 1;
    return c;
}

/* Push a free block onto its size class (LIFO). LIFO matters: the remainder
 * carved off by the previous allocation lands at the head of its class, so the
 * next allocation of a similar size reuses it immediately. */
static void fl_push(malloc_t* m, mem_block_t* b) {
    mem_block_t** head = &m->free_class[trunk_block_class(b->size)];
    *fl_next_slot(b) = *head;
    *fl_prev_slot(b) = NULL;
    if(*head != NULL)
        *fl_prev_slot(*head) = b;
    *head = b;
}

/* Drop a block from its size class. Must be called while the block's payload
 * still holds the links and its size is still the one it was pushed with --
 * i.e. before it is merged into a neighbour, shrunk away, split, or handed out
 * to a caller. */
static void fl_unlink(malloc_t* m, mem_block_t* b) {
    mem_block_t** head = &m->free_class[trunk_block_class(b->size)];
    mem_block_t* nx = *fl_next_slot(b);
    mem_block_t* pv = *fl_prev_slot(b);
    if(pv != NULL)
        *fl_next_slot(pv) = nx;
    else
        *head = nx;
    if(nx != NULL)
        *fl_prev_slot(nx) = pv;
    *fl_next_slot(b) = NULL;
    *fl_prev_slot(b) = NULL;
}

static mem_block_t* gen_block(char* p, ewokos_addr_t size) {
    ewokos_addr_t block_size = sizeof(mem_block_t);
    mem_block_t* block = (mem_block_t*)p;
    block->next = block->prev = NULL;
    block->mem = p + block_size;
    block->size = size - block_size;
    return block;
}

mem_block_t* get_block(char* p) {
    if(p == NULL)
        return NULL;

    uint32_t block_size = sizeof(mem_block_t);
    if(((ewokos_addr_t)p) < (ewokos_addr_t)block_size)
        return NULL;

    mem_block_t* block = (mem_block_t*)(p - block_size);
    return block;
}

/*if block size much bigger than the size required, break to two blocks*/
static void try_break(malloc_t* m, mem_block_t* block, ewokos_addr_t size) {
    ewokos_addr_t block_size = sizeof(mem_block_t);
    //required more than half size of block. no break.
    if((block_size+size) > (ewokos_addr_t)(block->size/2))
        return;

    //do break;
    char* p = block->mem + size;
    mem_block_t* newBlock = gen_block(p, block->size - size);
    newBlock->used = 0; //break a new free block.

    block->size = size;
    newBlock->next = block->next;
    if(newBlock->next != NULL)
        newBlock->next->prev = newBlock;

    newBlock->prev = block;
    block->next = newBlock;

    if(m->tail == block)
        m->tail = newBlock;

    /* a new free block just appeared: publish it on its size class */
    fl_push(m, newBlock);
    m->free_bytes += newBlock->size;
}

/* O(1) validation of a block candidate without scanning from head.
Returns the block's prev via prev_out when the block (and its backward
link) look sane, so callers can resume a walk from it directly. */
static mem_block_t* trunk_check_block(malloc_t* m, mem_block_t* b,
        ewokos_addr_t heap_end, mem_block_t** prev_out) {
    if(b == NULL || m->head == NULL)
        return NULL;
    if(!trunk_ptr_in_heap(m->head, heap_end, b) || !trunk_ptr_aligned(b))
        return NULL;

    mem_block_t* prev = b->prev;
    if(prev != NULL &&
            (!trunk_ptr_in_heap(m->head, heap_end, prev) ||
             !trunk_ptr_aligned(prev) || prev->next != b))
        return NULL; /* corrupt backward link */
    if(!trunk_block_sane(m->head, heap_end, prev, b))
        return NULL;
    if(prev_out != NULL)
        *prev_out = prev;
    return b;
}

char* trunk_malloc(malloc_t* m, ewokos_addr_t size) {
    mem_block_t* block;
    ewokos_addr_t heap_end;
    if(m == NULL)
        return NULL;

    trunk_lock_heap(m);
    /* 16-byte payload alignment (NEON/C++ minimums on this tree); every
       block is also large enough for the intrusive free-list links */
    size = ALIGN_UP(size, 16);
    if(size < TRUNK_FREE_LINK_BYTES)
        size = TRUNK_FREE_LINK_BYTES;
    heap_end = trunk_heap_end(m);

    /* Take a block from the size-class free lists -- never walk the physical
     * chain, which carries one node per live allocation and is overwhelmingly
     * used blocks (xBrowser on a CSS-heavy page: ~1.3M blocks). Searching that
     * chain cost milliseconds per allocation, so every tick overran its budget
     * and the xwin event loop starved.
     *
     * From trunk_request_class(size) upwards every block in a class is by
     * construction >= size, so taking a class head needs neither a size check
     * nor a search: allocation stays O(1) however fragmented the heap gets.
     * The single class below that may still hold a block big enough, so its
     * head gets one opportunistic check to keep internal fragmentation down. */
    {
        int c = trunk_block_class(size);
        int c_fit = trunk_request_class(size);
        if(c < c_fit) {
            mem_block_t* cur = m->free_class[c];
            if(cur != NULL && !cur->used && cur->size >= size &&
                    trunk_block_sane(m->head, heap_end, cur->prev, cur)) {
                ewokos_addr_t whole = cur->size;
                fl_unlink(m, cur);
                cur->used = 1;
                try_break(m, cur, size);
                m->free_bytes -= whole;
                m->used_bytes += cur->size;
                m->start = cur->next;
                trunk_unlock_heap(m);
                return cur->mem;
            }
        }
        for(c = c_fit; c < TRUNK_FREE_CLASSES; c++) {
            mem_block_t* cur = m->free_class[c];
            while(cur != NULL) {
                mem_block_t* nx = *fl_next_slot(cur);
                if(!cur->used && cur->size >= size &&
                        trunk_block_sane(m->head, heap_end, cur->prev, cur)) {
                    ewokos_addr_t whole = cur->size;
                    fl_unlink(m, cur);
                    cur->used = 1;
                    /* any remainder is republished on its own size class */
                    try_break(m, cur, size);
                    m->free_bytes -= whole;
                    m->used_bytes += cur->size;
                    m->start = cur->next;
                    trunk_unlock_heap(m);
                    return cur->mem;
                }
                /* Only the open-ended top class can hold blocks that are too
                 * small for the request, so this inner loop runs at most once
                 * for every other class. */
                if(c != TRUNK_FREE_CLASSES - 1)
                    break;
                cur = nx;
            }
        }
        /* no class holds a block for this size: fall through and expand */
    }

    /*Can't find any available block, expand pages*/
    ewokos_addr_t block_size = sizeof(mem_block_t);
    ewokos_addr_t expand_size = size + block_size;

    ewokos_addr_t npages = expand_size / m->seg_size;
    if((expand_size % m->seg_size) > 0)
        npages++;
    /* the expand callback takes a int32_t page count */
    if(npages > 0x7fffffffu) {
        trunk_unlock_heap(m);
        return NULL;
    }
    uint32_t pages = (uint32_t)npages;

    char* p = (char*)m->get_mem_tail(m->arg);
    if(m->expand(m->arg, pages) != 0) {
        trunk_unlock_heap(m);
        return NULL;
    }

    block = gen_block(p, (ewokos_addr_t)pages*m->seg_size);
    block->used = 1;

    if(m->head == NULL) {
        m->head = block;
    }

    if(m->tail == NULL) {
        m->tail = block;
    }
    else {
        m->tail->next = block;
        block->prev = m->tail;
        m->tail = block;
    }

    try_break(m, block, size);
    m->used_bytes += block->size;
    m->start = block;
    trunk_unlock_heap(m);
    return block->mem;
}

/*
try to merge around free blocks.
*/
static mem_block_t* try_merge(malloc_t* m, mem_block_t* block) {
    mem_block_t* b;
    mem_block_t* ret = block;
    uint32_t block_size = sizeof(mem_block_t);
    ewokos_addr_t heap_end = trunk_heap_end(m);
    //try next block
    b = block->next;
    if(b != NULL && b->used == 0) {
        mem_block_t* bn = b->next;
        /* bn is one hop past the validated range; check it before linking
        (so a corrupt forward link can no longer be dereferenced) */
        if(bn != NULL &&
                (m->head == NULL ||
                 !trunk_ptr_in_heap(m->head, heap_end, bn) ||
                 !trunk_ptr_aligned(bn)))
            return ret; /* leave list untouched */
        /* b is about to disappear into block: drop it from the free list while
         * its payload still holds the links (afterwards those bytes belong to
         * the merged block's payload and a stale entry would be fatal). */
        fl_unlink(m, b);
        block->size += (b->size + block_size);
        /* b's payload was already counted free; the absorbed header bytes
         * become free payload too */
        m->free_bytes += block_size;
        block->next = bn;
        if(bn != NULL)
            bn->prev = block;
        else
            m->tail = block;
    }

    //try left block
    b = block->prev;
    if(b != NULL && b->used == 0) {
        fl_unlink(m, b); /* see above: b absorbs block, so b's links must go */
        b->size += (block->size + block_size);
        m->free_bytes += block_size; /* absorbed header, as above */
        b->next = block->next;
        if(b->next != NULL)
            b->next->prev = b;
        else
            m->tail = b;
        ret = b;
    }

    return ret;
}

/*
try to shrink the pages.
*/
static void try_shrink(malloc_t* m) {
    uint32_t block_size = sizeof(mem_block_t);
    ewokos_addr_t heap_end;
    ewokos_addr_t span;
    uint32_t pages;
    ewokos_addr_t addr = (ewokos_addr_t)m->tail;
    //check if page aligned.
    if(m->tail == NULL ||
            m->tail->used == 1 ||
            (addr % (ewokos_addr_t)m->seg_size) != 0)
        return;

    /* Never trust the tail's size field on its own. It lives in the block
     * header, so a single wild write turns it into a huge value; the release
     * below would then hand the kernel far more pages than the heap spans,
     * driving the process break below the heap base. The next expansion would
     * build its block at that stale low address and fault on the first store
     * past the header. Validate the whole block and clamp the release to the
     * span the heap actually covers. */
    heap_end = trunk_heap_end(m);
    if(!trunk_block_sane(m->head, heap_end, m->tail->prev, m->tail))
        return;
    if(heap_end <= addr)
        return;
    span = heap_end - addr;

    pages = (uint32_t)((m->tail->size+block_size) / m->seg_size);
    if(pages == 0)
        return;
    if((ewokos_addr_t)pages * (ewokos_addr_t)m->seg_size > span)
        pages = (uint32_t)(span / (ewokos_addr_t)m->seg_size);
    if(pages == 0)
        return;
    /* This block is about to be returned to the kernel: drop it from its size
     * class first, while its payload still holds the links and its size is
     * still the one it was pushed with. Leaving it on the list would hand out
     * unmapped memory on the next allocation. */
    fl_unlink(m, m->tail);
    m->free_bytes -= m->tail->size;
    m->tail = m->tail->prev;
    if(m->tail != NULL)
        m->tail->next = NULL;
    else
        m->head = NULL;
    m->shrink(m->arg, pages);
}

/*
 * Return the interior pages of a large free block to the kernel
 * (madvise(DONTNEED)-style). try_shrink() can only give back the TAIL block,
 * so a big hole freed below live allocations used to pin its physical pages
 * until process exit - e.g. a browser navigating away from a heavy page freed
 * ~74MB into the heap yet the break never moved. Here the dead payload goes
 * back immediately while the block stays on its size class at the same
 * address; reuse refaults zero pages through the kernel demand-fault path.
 *
 * Only bytes strictly past the free-list links are offered: the block header
 * and both link words must stay resident (every merge/unlink/sanity check
 * reads them). The kernel rounds the range inward to whole pages, so the
 * page carrying the header/links and any trailing partial page - which may
 * hold the NEXT block's header - are never released.
 */
static void try_release(malloc_t* m, mem_block_t* block) {
    if(m->release == NULL || block == NULL || block->used != 0)
        return;
    if(block->size < TRUNK_RELEASE_MIN_BYTES)
        return;
    /* Only when the heap is predominantly hollow. Returning a big transient
     * block mid-workload (alloc/free churn of a live page) would force a
     * kernel zero-page refault on its very next reuse - measured several-fold
     * slowdown on allocation-heavy JS. A navigation teardown instead leaves
     * free >> used, which is exactly when the pages should go back. */
    if(m->free_bytes <= m->used_bytes)
        return;

    ewokos_addr_t start = (ewokos_addr_t)block->mem + TRUNK_FREE_LINK_BYTES;
    ewokos_addr_t end = (ewokos_addr_t)block->mem + block->size;
    if(end <= start)
        return;
    m->release(m->arg, start, end - start);
}

/* The hollow gate above blocks release while a page is live, so the blocks
 * freed EARLY in a teardown (vm_close frees the heavy globals first, while
 * used still dominates) are pushed onto the free lists unreleased and would
 * never be revisited - each later free only inspects its own block. When the
 * heap crosses into predominantly-free, sweep every size class once and hand
 * back the interior pages of ALL holes: a page torn down by the VM leaves
 * its strings interleaved with surviving engine allocations, so the holes
 * are numerous and mid-sized rather than a few giant merged blocks - a
 * size floor here would strand most of the dead weight. The kernel rounds
 * each range inward to whole pages, so small blocks simply release nothing.
 * Runs only on the transition, so steady-state churn pays nothing. */
static void try_release_sweep(malloc_t* m) {
    if(m->release == NULL)
        return;
    for(int c = 0; c < TRUNK_FREE_CLASSES; c++) {
        mem_block_t* b = m->free_class[c];
        while(b != NULL) {
            mem_block_t* nx = *fl_next_slot(b);
            ewokos_addr_t start = (ewokos_addr_t)b->mem + TRUNK_FREE_LINK_BYTES;
            ewokos_addr_t end = (ewokos_addr_t)b->mem + b->size;
            if(end > start)
                m->release(m->arg, start, end - start);
            b = nx;
        }
    }
}

void trunk_free(malloc_t* m, char* p) {
    if(m == NULL)
        return;

    trunk_lock_heap(m);
    /* locate and validate the block in O(1) (no scan from head): with many
    small heap blocks the old from-head validation scan made every free
    O(block_count), turning alloc-heavy workloads quadratic. */
    mem_block_t* block = trunk_check_block(m, get_block(p), trunk_heap_end(m), NULL);
    if(block == NULL) {
        trunk_unlock_heap(m);
        return;
    }
    if(block->used == 0) {
        trunk_unlock_heap(m);
        return;
    }

    int was_hollow = (m->free_bytes > m->used_bytes);
    block->used = 0; //mark as free.
    m->used_bytes -= block->size;
    m->free_bytes += block->size;
    block = try_merge(m, block);
    if(block == NULL) {
        trunk_unlock_heap(m);
        return;
    }
    /* Publish the (possibly merged) free block on the size class matching its
     * new, post-merge size. */
    fl_push(m, block);
    if(m->start == 0 || m->start >= block)
        m->start = block->prev;
    /* Give the dead interior pages back before the tail-shrink attempt: a
     * hole below live allocations can never reach try_shrink(), and if the
     * tail does shrink afterwards its sweep skips the already-unmapped
     * pages (unmap_page_ref tolerates holes). On the transition into a
     * predominantly-free heap, sweep ALL large holes instead - the ones
     * freed earlier in this teardown were gated out and never revisited. */
    if(!was_hollow && m->free_bytes > m->used_bytes)
        try_release_sweep(m);
    else
        try_release(m, block);
    if(m->shrink != NULL)
        try_shrink(m);
    trunk_unlock_heap(m);
}

ewokos_addr_t trunk_msize(malloc_t* m, char* p) {
    if(m == NULL)
        return 0;

    trunk_lock_heap(m);
    /* O(1) like trunk_free(): the block header sits right in front of p, so
     * validating it locally is enough. This used to walk the whole chain from
     * the head, making realloc() O(block_count) -- and since std::string and
     * std::vector grow through realloc, an allocation-heavy workload such as
     * litehtml parsing CSS became quadratic (hundreds of thousands of live
     * blocks x a per-block sanity check on every growth step). */
    mem_block_t* block = trunk_check_block(m, get_block(p), trunk_heap_end(m), NULL);
    if(block == NULL) {
        trunk_unlock_heap(m);
        return 0;
    }

    ewokos_addr_t size = block->size;
    trunk_unlock_heap(m);
    return size;
}

void trunk_stat(malloc_t* m, uint32_t* blocks, uint32_t* free_blocks,
        uint32_t* used_bytes, uint32_t* free_bytes,
        uint32_t* free_list_len, uint32_t* free_list_max) {
    uint32_t nblocks = 0;
    uint32_t nfree = 0;
    ewokos_addr_t used = 0;
    ewokos_addr_t freem = 0;
    uint32_t nlist = 0;
    ewokos_addr_t listmax = 0;

    if(m != NULL) {
        mem_block_t* block;
        trunk_lock_heap(m);
        block = m->head;
        while(block != NULL) {
            nblocks++;
            if(block->used)
                used += block->size;
            else {
                nfree++;
                freem += block->size;
            }
            block = block->next;
        }
        /* Walk every size class: the total must match the free count found on
         * the physical chain above, otherwise a class list drifted out of sync
         * (a block changed size or disappeared while still linked). */
        for(int c = 0; c < TRUNK_FREE_CLASSES && nlist <= nblocks + 1; c++) {
            block = m->free_class[c];
            while(block != NULL && nlist <= nblocks + 1) {
                nlist++;
                if(block->size > listmax)
                    listmax = block->size;
                block = *fl_next_slot(block);
            }
        }
        trunk_unlock_heap(m);
    }

    if(blocks != NULL)
        *blocks = nblocks;
    if(free_blocks != NULL)
        *free_blocks = nfree;
    if(used_bytes != NULL)
        *used_bytes = (uint32_t)used;
    if(free_bytes != NULL)
        *free_bytes = (uint32_t)freem;
    if(free_list_len != NULL)
        *free_list_len = nlist;
    if(free_list_max != NULL)
        *free_list_max = (uint32_t)listmax;
}

#ifdef __cplusplus
}
#endif
