#include <mm/ipc_buffer.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <kernel/system.h>
#include <ipc_msg.h>
#include <kstring.h>
#include <stddef.h>

/* The owning proc_space_t list holds the backing even with no mappings.
 * Threads share a single view. No user ID can select a different space.
 * Like page tables, these kalloc pages stay busy with zero _pages_ref:
 * compaction must not relocate a page behind this array of kernel aliases.
 * Thus use map_page/unmap_page, never the heap's *_ref operations. */
typedef struct ipc_mem_object {
    struct ipc_mem_object* next;
    ipc_mem_t handle;
    uint32_t size, pages;
    uint32_t rights, map_refs;
    ewokos_addr_t base;
    void* backing[];
} object_t;

static ipc_mem_t last_id;

bool ipc_buffer_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end) {
    if(start >= DL_WINDOW_END || end <= DL_WINDOW_BASE)
        return false;
    for(const object_t* o = space->ipc_buffers; o; o = o->next) {
        /* Keep the complete VA reservation even between unmap and remap. */
        if(start < o->base + ALIGN_UP(o->size, DL_WINDOW_SLOT) && end > o->base)
            return true;
    }
    return false;
}

static void revoke(proc_space_t* space, object_t* o, uint32_t pages) {
    if(pages) {
        unmap_pages(space->vm, o->base, pages);
        /* Publish revocation on all cores before any page is recycled. */
        flush_tlb_range(o->base, pages);
    }
    o->map_refs = 0;
    o->rights = 0;
}

static void destroy(proc_space_t* space, object_t* o) {
    if(o->map_refs)
        revoke(space, o, o->pages);
    for(uint32_t i = 0; i < o->pages; i++)
        kfree_page(o->backing[i]);
    kfree(o);
}

void ipc_buffer_release_all(proc_space_t* space) {
    while(space->ipc_buffers) {
        object_t* o = space->ipc_buffers;
        space->ipc_buffers = o->next;
        destroy(space, o);
    }
}

static int attach(proc_space_t* space, object_t* o, uint32_t rights) {
    if(rights != IPC_BUFFER_READ && rights != IPC_BUFFER_RW)
        return IPC_MSG_INVALID;
    if(o->map_refs) {
        if(o->rights != rights)
            return IPC_MSG_BUSY;
        if(o->map_refs == 0xffffffffu)
            return IPC_MSG_LIMIT;
        o->map_refs++;
        return 0;
    }

    uint32_t access = rights == IPC_BUFFER_RW ? AP_RW_RW : AP_RW_R;
    for(uint32_t i = 0; i < o->pages; i++) {
        ewokos_addr_t va = o->base + (ewokos_addr_t)i * PAGE_SIZE;
        /* A device mapping created before the reservation must survive. */
        if(resolve_phy_address(space->vm, va) != 0) {
            revoke(space, o, i);
            return IPC_MSG_BUSY;
        }
        if(map_page(space->vm, va, V2P(o->backing[i]), access, PTE_ATTR_WRBACK) != 0) {
            revoke(space, o, i);
            return IPC_MSG_NOMEM;
        }
        arch_mark_pte_noexec(space->vm, va);
    }
    flush_tlb_range(o->base, o->pages);
    o->rights = rights;
    o->map_refs = 1;
    return 0;
}

static int allocate(proc_space_t* space, uint32_t size, object_t** out) {
    if(!size || size > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    uint32_t bytes = ALIGN_UP(size, PAGE_SIZE);
    uint32_t count = 0, total = bytes;
    for(object_t* o = space->ipc_buffers; o; o = o->next) {
        total += o->pages * PAGE_SIZE;
        count++;
    }
    if(count >= IPC_BUFFER_MAX_COUNT || total > IPC_BUFFER_MAX_BYTES ||
            last_id == ~(ipc_mem_t)0)
        return IPC_MSG_LIMIT;

    ewokos_addr_t base = dl_window_find(space, bytes);
    if(!base || get_free_mem_size() < bytes)
        return IPC_MSG_NOMEM;
    uint32_t pages = bytes / PAGE_SIZE;
    object_t* o = kmalloc(sizeof(*o) + pages * sizeof(void*));
    if(!o)
        return IPC_MSG_NOMEM;
    memset(o, 0, sizeof(*o));
    o->size = size;
    o->base = base;
    /* Count only acquired pages so every failure has the same unwind path. */
    while(o->pages < pages) {
        void* page = kalloc_page();
        if(!page) {
            destroy(space, o);
            return IPC_MSG_NOMEM;
        }
        memset(page, 0, PAGE_SIZE);
        o->backing[o->pages++] = page;
    }
    int rc = attach(space, o, IPC_BUFFER_RW);
    if(rc) {
        destroy(space, o);
        return rc;
    }
    o->handle = ++last_id;
    o->next = space->ipc_buffers;
    space->ipc_buffers = o;
    *out = o;
    return 0;
}

int ipc_buffer_dispatch(proc_t* task, uint32_t op, uint32_t handle, ewokos_addr_t arg) {
    proc_space_t* space = task->space;
    ipc_buffer_t info;
    if(op == EWOK_MB_BUFFER_ALLOC || op == EWOK_MB_BUFFER_MAP || op == EWOK_MB_BUFFER_INFO) {
        if(!user_write_ok(task, arg, sizeof(info)))
            return IPC_MSG_INVALID;
    }
    object_t* o;
    if(op == EWOK_MB_BUFFER_ALLOC) {
        /* The second syscall argument carries the requested byte count. */
        int rc = allocate(space, handle, &o);
        if(rc)
            return rc;
    }
    else {
        object_t** link = &space->ipc_buffers;
        while(*link && (*link)->handle != handle)
            link = &(*link)->next;
        o = *link;
        if(!o)
            return IPC_MSG_CLOSED;

        switch(op) {
        case EWOK_MB_BUFFER_MAP: {
            /* The only user-provided field interpreted on map is rights. */
            if(!user_read_ok(task, arg, sizeof(info)))
                return IPC_MSG_INVALID;
            memcpy(&info, (void*)arg, sizeof(info));
            int rc = attach(space, o, info.rights);
            if(rc)
                return rc;
            break;
        }
        case EWOK_MB_BUFFER_UNMAP:
            if(!o->map_refs)
                return IPC_MSG_INVALID;
            if(--o->map_refs == 0)
                revoke(space, o, o->pages);
            return 0;
        case EWOK_MB_BUFFER_FREE:
            if(o->map_refs > 1)
                return IPC_MSG_BUSY;
            *link = o->next;
            destroy(space, o);
            return 0;
        case EWOK_MB_BUFFER_INFO:
            break;
        default:
            return IPC_MSG_INVALID;
        }
    }
    memset(&info, 0, sizeof(info));
    info.handle = o->handle;
    info.addr = o->map_refs ? (void*)o->base : NULL;
    info.size = o->size;
    info.capacity = o->pages * PAGE_SIZE;
    info.map_refs = o->map_refs;
    info.rights = o->rights;
    memcpy((void*)arg, &info, sizeof(info));
    return 0;
}
