#include <mm/kmalloc_vm.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/mmu.h>
#include <mm/mmudef.h>
#include <kernel/kernel.h>
#include <kernel/hw_info.h>
#include <kernel/system.h>
#include <kstring.h>
#include <kprintf.h>
#include <stddef.h>


static ewokos_addr_t km_vm_mem_tail = 0;

typedef struct km_vm {
    ewokos_addr_t addr; //memory block base address
    uint32_t pages; //memory pages
    uint32_t used; //used or free
    /* vm the block is mapped into while used. Free blocks carry a stale
       value and may be reused by any vm (their pages are already unmapped).
       clone blocks duplicate another vm's VA (fork from a thread); they
       never split or merge, so the address-ordered free list stays sane. */
    page_dir_entry_t* vm;
    uint32_t clone;
    struct km_vm* next;
    struct km_vm* prev;
} km_vm_t;

static km_vm_t* _km_vm_head = NULL;
static km_vm_t* _km_vm_tail = NULL;

void kmalloc_vm_init() {
    //share memory base address at virtual address 1GB
    km_vm_mem_tail = ALIGN_UP((ewokos_addr_t)KMALLOC_VM_BASE, PAGE_SIZE);
    _km_vm_head = NULL;
    _km_vm_tail = NULL;
}

static km_vm_t* km_vm_new(void) {
    km_vm_t* ret = (km_vm_t*)kmalloc(sizeof(km_vm_t));
    if(ret == NULL)
        return NULL;

    memset(ret, 0, sizeof(km_vm_t));
    return ret;
}

static void km_vm_unmap_pages(page_dir_entry_t *vm, ewokos_addr_t addr, uint32_t pages) {
    uint32_t i;
    for (i = 0; i < pages; i++) {
        ewokos_addr_t physical_addr = resolve_phy_address(vm, addr);

        //get the kernel address for kalloc/kfree
        ewokos_addr_t kernel_addr = P2V(physical_addr);
        /* Revoke the writable PTE and invalidate every core's TLB BEFORE the
         * page returns to the allocator (same order as km_shrink): a page must
         * never re-enter the free list while a writable alias - or a stale TLB
         * entry on another core - still resolves to it, or a concurrent store
         * overwrites the free-list node and a later kalloc_contig() faults. */
        unmap_page(vm, addr);
        flush_tlb();
        kfree_page((void *)kernel_addr);
        addr += PAGE_SIZE;
    }
}

static int32_t km_vm_map_pages(page_dir_entry_t *vm, ewokos_addr_t addr, uint32_t pages) {
    ewokos_addr_t old_addr = addr;
    uint32_t i;
    for (i = 0; i < pages; i++) {
        void *page = kalloc_page();
        if(page == NULL) {
            printf("km_vm_map: kalloc failed!\n", (ewokos_addr_t)page);
            km_vm_unmap_pages(vm, old_addr, i);
            return -1;
        }
        memset(page, 0, PAGE_SIZE);

        if(map_page(vm,
                addr,
                V2P(page),
                AP_RW_RW, PTE_ATTR_WRBACK) != 0) {
            /* page-table memory ran out: hand the page back and unwind,
               never publish a half-mapped block */
            kfree_page(page);
            km_vm_unmap_pages(vm, old_addr, i);
            return -1;
        }
        addr += PAGE_SIZE;
    }
    flush_tlb();
    return 0;
}

/* The window is shared by every process, so running out of it fails thread
 * creation and ipc/interrupt/signal stack setup system-wide while unrelated
 * processes keep working - invisible unless it is said out loud. At most one
 * line a second; the count covers the refusals in between. */
static void km_vm_report_full(uint32_t pages) {
    static uint32_t refused = 0;
    static uint32_t last_sec = 0;

    refused++;
    if(refused != 1 && _kernel_info.uptime_sec == last_sec)
        return;
    last_sec = _kernel_info.uptime_sec;
    printf("kmalloc_vm: window full (%d pages wanted, %dMB window, %d refused): thread/ipc stack allocation fails\n",
            pages, (uint32_t)(KMALLOC_VM_SIZE / MB), refused);
}

void* kmalloc_vm(page_dir_entry_t *vm, uint32_t size) {
    if(size == 0)
        return NULL;
    size = ALIGN_UP(size, PAGE_SIZE);
    ewokos_addr_t addr = km_vm_mem_tail;
    /* size is page-aligned above: exactly the pages asked for. (This used to
     * add one: a 65th page per thread stack that nothing uses and that
     * thread_stack_alloc() never marked no-exec.) */
    uint32_t pages = size / PAGE_SIZE;
    
    km_vm_t* i = _km_vm_head;
    while(i != NULL) { //search for available memory block
        if(!i->used && i->pages >= pages)
            break;
        i = i->next;
    }

    if(i != NULL) { //avaible item found.
        addr =  i->addr;
        if(i->pages > pages) { //try split one item to two;
            km_vm_t* tmp = km_vm_new();
            if(tmp != NULL) {
                tmp->pages = i->pages -  pages;
                tmp->addr = i->addr + (pages * PAGE_SIZE);
                i->pages = pages;
                tmp->next = i->next;
                tmp->prev = i;
                if(i->next != NULL)
                    i->next->prev = tmp;
                i->next = tmp;
                if(i == _km_vm_tail)
                    _km_vm_tail = tmp;
            }
        }
    }
    else { // not found, need to expand pages for new block.
        /* the block may end exactly at the window end (exclusive bound) */
        if((km_vm_mem_tail + (ewokos_addr_t)pages*PAGE_SIZE) >
                ((ewokos_addr_t)KMALLOC_VM_BASE + (ewokos_addr_t)KMALLOC_VM_SIZE)) {
            km_vm_report_full(pages);
            return NULL;
        }

        i = km_vm_new();
        if(i == NULL) {
            return NULL;
        }
        i->addr = addr;
        if(_km_vm_head == NULL) {
            _km_vm_head = _km_vm_tail = i;
        }
        else  {
            _km_vm_tail->next = i;
            i->prev = _km_vm_tail;
            _km_vm_tail = i;
        }
        i->pages = pages;
        /* The VA is claimed as soon as the block is on the list. Moving the
         * tail only after a successful map left a failed block listed free
         * AT the tail: a later request it could not satisfy (or one that
         * split it) then carved a second block out of the same VA. */
        km_vm_mem_tail += (ewokos_addr_t)pages * PAGE_SIZE;
    }		

    if(km_vm_map_pages(vm, i->addr, i->pages) != 0) {
        return NULL;
    }

    i->vm = vm;
    i->used = 1;
    return (void*)i->addr;
}

static km_vm_t* km_vm_item_by_addr(page_dir_entry_t *vm, void* addr) { //get km_vm item by addr.
    km_vm_t* i = _km_vm_head;
    while(i != NULL) {
        if(i->used && i->addr == (ewokos_addr_t)addr && i->vm == vm)
            return i;
        i = i->next;
    }
    return NULL;
}

/* unlink a block without merging (clone blocks share their VA with the
   original, so coalescing them into address-adjacent neighbors would
   corrupt the free list) */
static void km_vm_unlink(km_vm_t* it) {
    if(it->prev != NULL)
        it->prev->next = it->next;
    else
        _km_vm_head = it->next;
    if(it->next != NULL)
        it->next->prev = it->prev;
    else
        _km_vm_tail = it->prev;
}

static void free_item(km_vm_t* it) {
    it->used = 0;
    if(it->next != NULL && !it->next->used) { //merge right free items
        km_vm_t* p = it->next;
        it->next = p->next;
        if(p->next != NULL)
            p->next->prev = it;
        else //tail
            _km_vm_tail = it;
        it->pages += p->pages;
        kfree(p);
    }

    if(it->prev != NULL && !it->prev->used) { //merge left free items
        km_vm_t* p = it->prev;
        p->next = it->next;
        if(it->next != NULL)
            it->next->prev = p;
        else
            _km_vm_tail = p;
        p->pages += it->pages;
        kfree(it);
        it = p;
    }
}

static void km_vm_unmap_it(page_dir_entry_t *vm, km_vm_t* it) {
    km_vm_unmap_pages(vm, it->addr, it->pages);
    flush_tlb();
    free_item(it);
}

void kfree_vm(page_dir_entry_t *vm, void* p) {
    km_vm_t* it = km_vm_item_by_addr(vm, p);
    if(it == NULL)
        return;
    if(it->clone) {
        km_vm_unmap_pages(vm, it->addr, it->pages);
        km_vm_unlink(it);
        kfree(it);
        return;
    }
    km_vm_unmap_it(vm, it);
}

void* kmalloc_vm_clone(page_dir_entry_t *to_vm, page_dir_entry_t *from_vm, void* addr) {
    km_vm_t* src = km_vm_item_by_addr(from_vm, addr);
    if(src == NULL)
        return NULL;
    if(km_vm_item_by_addr(to_vm, addr) != NULL)
        return addr; /* already cloned */

    km_vm_t* i = km_vm_new();
    if(i == NULL)
        return NULL;
    i->addr = src->addr;
    i->pages = src->pages;
    i->vm = to_vm;
    i->clone = 1;
    if(km_vm_map_pages(to_vm, i->addr, i->pages) != 0) {
        kfree(i);
        return NULL;
    }
    /* append at the tail: clone blocks never merge, so list position does
       not affect the address-ordered coalescing of regular blocks */
    i->prev = _km_vm_tail;
    if(_km_vm_tail != NULL)
        _km_vm_tail->next = i;
    else
        _km_vm_head = i;
    _km_vm_tail = i;
    i->used = 1;
    return (void*)i->addr;
}

void kmalloc_vm_release(page_dir_entry_t *vm) {
    /* free_item() may coalesce and kfree the block, so restart the scan
       after every release instead of walking with a cached next pointer */
    bool again = true;
    while(again) {
        again = false;
        for(km_vm_t* i = _km_vm_head; i != NULL; i = i->next) {
            if(!i->used || i->vm != vm)
                continue;
            km_vm_unmap_pages(vm, i->addr, i->pages);
            if(i->clone) {
                km_vm_unlink(i);
                kfree(i);
            }
            else {
                free_item(i);
            }
            again = true;
            break;
        }
    }
}
