#include <kernel/posix_ipc.h>
#include <mm/ipc_buffer.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/dma.h>
#include <kernel/cap.h>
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
    /* owner blocks detach/remap during a loan, registration or pin.
     * peer is set only after a successful receive. */
    ipc_conn_t conn;
    uint32_t generation, region_rights, inflight;
    uint32_t region_first, region_size;
    bool closing;
    ewokos_addr_t dma_base;
    uint32_t pin;
    bool device_active, device_used;
    proc_space_t *owner, *peer;
    struct ipc_mem_object* next_borrow;
    ewokos_addr_t peer_base;
    void* backing[];
} object_t;

static ipc_mem_t last_id;
static uint32_t generation;
static ipc_dma_stats_t devices;
/* No process PID can free a managed run via the separate DMA window. */
#define IPC_DMA_OWNER (-1)

static uint32_t peer_size(const object_t* o) {
    return o->generation ? o->region_size : o->size;
}

static uint32_t peer_pages(const object_t* o) {
    return ALIGN_UP(peer_size(o), PAGE_SIZE) / PAGE_SIZE;
}

bool ipc_buffer_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end) {
    if(start >= DL_WINDOW_END || end <= DL_WINDOW_BASE)
        return false;
    if(px_overlaps(space, start, end)) return true;
    for(const object_t* o = space->ipc_buffers; o; o = o->next) {
        /* Keep the complete VA reservation even between unmap and remap. */
        if(start < o->base + ALIGN_UP(o->size, DL_WINDOW_SLOT) && end > o->base)
            return true;
    }
    for(const object_t* o = space->ipc_borrows; o; o = o->next_borrow)
        if(start < o->peer_base + ALIGN_UP(peer_size(o), DL_WINDOW_SLOT) && end > o->peer_base)
            return true;
    return false;
}

static void unmap_view(proc_space_t* space, ewokos_addr_t base, uint32_t pages) {
    if(pages) {
        unmap_pages(space->vm, base, pages);
        /* Finish invalidation on all cores before exposing another view. */
        flush_tlb_range(base, pages);
    }
}

static void revoke(proc_space_t* space, object_t* o, uint32_t pages) {
    unmap_view(space, o->base, pages);
    o->map_refs = 0;
    o->rights = 0;
}

static void destroy(proc_space_t* space, object_t* o) {
    if(o->map_refs)
        revoke(space, o, o->pages);
    if(o->dma_base) {
        /* Drop only the CPU lease. dma_free detaches the owner while a
         * separate device pin prevents reuse, including on forced exit.
         * No hardware stop can be inferred from a missing process. */
        if(o->device_active) {
            devices.quarantined++;
            devices.quarantined_bytes += o->pages * PAGE_SIZE;
        }
        if(o->pin) dma_unpin(o->dma_base);
        dma_free(IPC_DMA_OWNER, o->dma_base);
    } else {
        for(uint32_t i = 0; i < o->pages; i++)
            kfree_page(o->backing[i]);
    }
    kfree(o);
}

void ipc_buffer_release_all(proc_space_t* space) {
    space->region_maps = space->region_reuses = 0;
    while(space->ipc_buffers) {
        object_t* o = space->ipc_buffers;
        space->ipc_buffers = o->next;
        /* A delivered packet can outlive its sender. The receiving task
         * retains the only mapping until reply or teardown. */
        if(o->peer) {
            if(o->generation) {
                revoke(space, o, o->pages);
                o->closing = true;
            }
            o->owner = NULL;
            o->next = NULL;
            continue;
        }
        destroy(space, o);
    }
}

static int map_range(proc_space_t* space, object_t* o, ewokos_addr_t base,
                     uint32_t rights, uint32_t first, uint32_t pages) {
    uint32_t access = rights == IPC_BUFFER_RW ? AP_RW_RW : AP_RW_R;
    for(uint32_t i = 0; i < pages; i++) {
        ewokos_addr_t va = base + (ewokos_addr_t)i * PAGE_SIZE;
        /* A device mapping created before the reservation must survive. */
        if(resolve_phy_address(space->vm, va) != 0) {
            unmap_view(space, base, i);
            return IPC_MSG_BUSY;
        }
        if(map_page(space->vm, va, V2P(o->backing[first+i]), access,
                o->dma_base ? PTE_ATTR_SYS_DMA : PTE_ATTR_WRBACK) != 0) {
            unmap_view(space, base, i);
            return IPC_MSG_NOMEM;
        }
        arch_mark_pte_noexec(space->vm, va);
    }
    flush_tlb_range(base, pages);
    return 0;
}

static int map_view(proc_space_t* space, object_t* o, ewokos_addr_t base, uint32_t rights) {
    return map_range(space, o, base, rights, 0, o->pages);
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

    int rc = map_view(space, o, o->base, rights);
    if(rc)
        return rc;
    o->rights = rights;
    o->map_refs = 1;
    return 0;
}

static int check_quota(proc_space_t* space, uint32_t bytes) {
    uint32_t count = 0, total = bytes;
    for(object_t* o = space->ipc_buffers; o; o = o->next) {
        total += o->pages * PAGE_SIZE;
        count++;
    }
    if(count >= IPC_BUFFER_MAX_COUNT || total > IPC_BUFFER_MAX_BYTES ||
            last_id == ~(ipc_mem_t)0)
        return IPC_MSG_LIMIT;

    return 0;
}

static int allocate(proc_space_t* space, uint32_t size, bool dma, object_t** out) {
    if(!size || size > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    uint32_t bytes = ALIGN_UP(size, PAGE_SIZE);
    int quota = check_quota(space, bytes);
    if(quota)
        return quota;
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
    if(dma) {
        o->dma_base = dma_alloc(IPC_DMA_OWNER, bytes);
        if(!o->dma_base) {
            kfree(o);
            return IPC_MSG_NOMEM;
        }
    }
    /* Count only acquired pages so every failure has the same unwind path. */
    while(o->pages < pages) {
        void* page = dma ? (void*)P2V(o->dma_base + o->pages * PAGE_SIZE) : kalloc_page();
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

static void detach_peer(object_t* o) {
    if(o->peer) {
        unmap_view(o->peer, o->peer_base, peer_pages(o));
        object_t** link = &o->peer->ipc_borrows;
        while(*link != o)
            link = &(*link)->next_borrow;
        *link = o->next_borrow;
        o->peer = NULL;
        o->next_borrow = NULL;
        o->peer_base = 0;
    }
}

static void unregister_region(object_t* o) {
    detach_peer(o);
    if(!o->owner) {
        destroy(NULL, o);
        return;
    }
    o->conn = o->generation = o->region_rights = 0;
    o->region_first = o->region_size = 0;
    o->closing = false;
    o->owner = NULL;
}

bool ipc_region_matches(const object_t* loan, ipc_conn_t conn) {
    return loan && loan->generation && loan->conn == conn;
}

void ipc_region_revoke(proc_space_t* owner, ipc_conn_t conn) {
    for(object_t* o = owner->ipc_buffers; o; o = o->next) {
        if(o->conn != conn) continue;
        /* Delivered views stay valid until reply, even after owner exit. */
        o->closing = true;
        if(!o->inflight)
            unregister_region(o);
    }
}

static ipc_region_stats_t region_stats(proc_space_t* space) {
    ipc_region_stats_t stats = {.maps=space->region_maps, .reuses=space->region_reuses};
    for(object_t* o = space->ipc_buffers; o; o = o->next) {
        if(o->pin) stats.pins++;
        if(!o->generation) continue;
        stats.active++;
        stats.bytes += peer_pages(o) * PAGE_SIZE;
        stats.inflight += o->inflight;
    }
    return stats;
}

static object_t* find_buffer(proc_space_t* space, ewokos_addr_t handle) {
    for(object_t* o = space->ipc_buffers; o; o = o->next)
        if(o->handle == handle) return o;
    return NULL;
}

static int register_region(proc_t* task, ipc_conn_t conn, ewokos_addr_t arg) {
    ipc_region_request_t req;
    if(!user_read_ok(task, arg, sizeof(req)) || !user_write_ok(task, arg, sizeof(req)))
        return IPC_MSG_INVALID;
    memcpy(&req, (void*)arg, sizeof(req));
    if(req.rights != IPC_BUFFER_READ && req.rights != IPC_BUFFER_RW)
        return IPC_MSG_INVALID;
    object_t* o = find_buffer(task->space, req.handle);
    if(!o) return IPC_MSG_CLOSED;
    if(o->owner || o->map_refs > 1) return IPC_MSG_BUSY;
    if(!o->map_refs || (o->rights & req.rights) != req.rights)
        return IPC_MSG_DENIED;
    if(req.offset >= o->size || req.length > o->size - req.offset ||
            (req.offset && !req.length) || req.offset % PAGE_SIZE || req.length % PAGE_SIZE)
        return IPC_MSG_INVALID;
    uint32_t grant = req.length ? req.length : o->size;
    ipc_region_stats_t stats = region_stats(task->space);
    if(generation == UINT32_MAX || stats.active >= IPC_REGION_MAX_COUNT ||
            stats.bytes + ALIGN_UP(grant, PAGE_SIZE) > IPC_REGION_MAX_BYTES)
        return IPC_MSG_LIMIT;
    /* Clear the tail only when the grant includes a partial page. */
    unsigned used = grant % PAGE_SIZE;
    if(used)
        memset((char*)o->backing[o->pages-1] + used, 0, PAGE_SIZE-used);
    o->owner = task->space;
    o->conn = conn;
    o->generation = ++generation;
    o->region_rights = req.rights;
    o->region_first = req.offset / PAGE_SIZE;
    o->region_size = grant;
    req.region = (ipc_region_t){o->handle, o->generation};
    memcpy((void*)arg, &req, sizeof(req));
    return 0;
}

int ipc_region_begin(proc_space_t* owner, ipc_conn_t conn, ipc_message_t* msg,
        uint32_t rights, object_t** loan) {
    object_t* o = find_buffer(owner, msg->args[0]);
    if(!o || !o->generation || o->generation != msg->args[1] || o->closing)
        return IPC_MSG_CLOSED;
    if(o->conn != conn || rights != o->region_rights) return IPC_MSG_DENIED;
    ewokos_addr_t offset = msg->args[2], length = msg->args[3];
    if(!length || offset >= o->region_size || length > o->region_size - offset)
        return IPC_MSG_INVALID;
    /* Bounded by total ticket count. No user pointer retained. */
    o->inflight++;
    *loan = o;
    return 0;
}

static int pin_buffer(proc_t* task, object_t* o, ewokos_addr_t arg) {
    if(!o->dma_base || o->rights != IPC_BUFFER_RW) return IPC_MSG_DENIED;
    if(o->map_refs != 1) return IPC_MSG_BUSY;
    if(!user_write_ok(task, arg, sizeof(ipc_dma_pin_t))) return IPC_MSG_INVALID;
    if(generation == UINT32_MAX || dma_pin(IPC_DMA_OWNER, o->dma_base, o->size))
        return IPC_MSG_LIMIT;
    o->owner = task->space;
    o->pin = ++generation;
    o->device_used = false;
    ipc_dma_pin_t pin;
    memset(&pin, 0, sizeof(pin));
    pin.id = o->handle;
    pin.generation = o->pin;
    pin.phys = o->dma_base;
    pin.size = o->size;
    memcpy((void*)arg, &pin, sizeof(pin));
    return 0;
}

/* One non-renewable device hold per lease avoids stale completion ABA.
 * Capable drivers are trusted to attest completion. A missing completion
 * permanently consumes this bounded budget until a hardware reset. */
static int begin_device(proc_t* task, object_t* o, ewokos_addr_t arg) {
    ipc_dma_pin_t pin;
    if(!user_read_ok(task, arg, sizeof(pin))) return IPC_MSG_INVALID;
    memcpy(&pin, (void*)arg, sizeof(pin));
    if(!o->pin || o->pin != pin.generation || pin.id != o->handle)
        return IPC_MSG_CLOSED;
    if(pin.size != o->size || pin.phys != o->dma_base) return IPC_MSG_INVALID;
    if(o->device_used) return IPC_MSG_BUSY;
    uint32_t bytes = o->pages * PAGE_SIZE;
    if(devices.holds >= IPC_DMA_MAX_DEVICES || bytes > IPC_DMA_MAX_BYTES - devices.bytes)
        return IPC_MSG_LIMIT;
    if(dma_pin(IPC_DMA_OWNER, o->dma_base, o->size)) return IPC_MSG_LIMIT;
    devices.holds++;
    devices.bytes += bytes;
    o->device_used = o->device_active = true;
    return 0;
}

int ipc_buffer_dispatch(proc_t* task, uint32_t op, uint32_t handle, ewokos_addr_t arg) {
    proc_space_t* space = task->space;
    ipc_buffer_t info;
    bool dma = op == EWOK_MB_BUFFER_ALLOC_DMA;
    if((dma || op == EWOK_MB_BUFFER_PIN || op == EWOK_MB_DMA_BEGIN ||
            op == EWOK_MB_DMA_STATS) && !proc_cap_has(task, CAP_DMA, CAP_W))
        return IPC_MSG_DENIED;
    if(op == EWOK_MB_DMA_STATS) {
        if(!user_write_ok(task, arg, sizeof(devices))) return IPC_MSG_INVALID;
        memcpy((void*)arg, &devices, sizeof(devices));
        return 0;
    }
    if(op == EWOK_MB_REGION_REGISTER)
        return register_region(task, handle, arg);
    if(op == EWOK_MB_REGION_STATS) {
        if(!user_write_ok(task, arg, sizeof(ipc_region_stats_t))) return IPC_MSG_INVALID;
        ipc_region_stats_t stats = region_stats(space);
        memcpy((void*)arg, &stats, sizeof(stats));
        return 0;
    }
    if(dma || op == EWOK_MB_BUFFER_ALLOC || op == EWOK_MB_BUFFER_MAP || op == EWOK_MB_BUFFER_INFO) {
        if(!user_write_ok(task, arg, sizeof(info)))
            return IPC_MSG_INVALID;
    }
    object_t* o;
    if(dma || op == EWOK_MB_BUFFER_ALLOC) {
        /* The second syscall argument carries the requested byte count. */
        int rc = allocate(space, handle, dma, &o);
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

        if(op == EWOK_MB_REGION_UNREGISTER) {
            if(!o->generation || o->generation != arg) return IPC_MSG_CLOSED;
            if(o->inflight) return IPC_MSG_BUSY;
            unregister_region(o);
            return 0;
        }
        if(op == EWOK_MB_DMA_BEGIN)
            return begin_device(task, o, arg);
        if(op == EWOK_MB_DMA_END) {
            if(!o->device_active || o->pin != arg) return IPC_MSG_CLOSED;
            if(dma_unpin(o->dma_base)) return IPC_MSG_INVALID;
            o->device_active = false;
            devices.holds--;
            devices.bytes -= o->pages * PAGE_SIZE;
            return 0;
        }
        if(op == EWOK_MB_BUFFER_UNPIN) {
            if(!o->pin || o->pin != arg) return IPC_MSG_CLOSED;
            if(o->device_active) return IPC_MSG_BUSY;
            if(dma_unpin(o->dma_base)) return IPC_MSG_INVALID;
            o->pin = 0;
            o->owner = NULL;
            return 0;
        }
        if(o->owner)
            return IPC_MSG_BUSY;
        if(op == EWOK_MB_BUFFER_PIN)
            return pin_buffer(task, o, arg);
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

/* The queue and transaction slot have already been reserved. Do not take
 * access away on a failed send, or revoke the syscall's own copyout page. */
int ipc_loan_begin(proc_space_t* owner, ipc_message_t* msg, ewokos_addr_t request, uint32_t request_size,
        struct ipc_mem_object** loan) {
    if(msg->args[0] != (ipc_mem_t)msg->args[0] ||
            (msg->args[1] != IPC_BUFFER_READ && msg->args[1] != IPC_BUFFER_RW))
        return IPC_MSG_INVALID;
    object_t* o = owner->ipc_buffers;
    while(o && o->handle != msg->args[0])
        o = o->next;
    if(!o)
        return IPC_MSG_CLOSED;
    if(o->dma_base) return IPC_MSG_DENIED;
    if(o->owner || o->map_refs > 1)
        return IPC_MSG_BUSY;
    if(!o->map_refs || (msg->args[1] & o->rights) != msg->args[1])
        return IPC_MSG_DENIED;
    if(request < o->base + o->pages * PAGE_SIZE &&
            request + request_size > o->base)
        return IPC_MSG_INVALID;

    msg->type = msg->args[1] == IPC_BUFFER_READ ? IPC_MSG_BORROW : IPC_MSG_BORROW_MUT;
    memset(msg->args, 0, sizeof(msg->args));
    /* Preserve rights and the single mapping reference for restoration.
     * The address reservation and non-leaf tables survive unmap_pages. */
    unmap_view(owner, o->base, o->pages);
    o->owner = owner;
    *loan = o;
    return 0;
}

static int map_peer(object_t* o, proc_space_t* peer, uint32_t rights) {
    uint32_t count = 0, bytes = peer_pages(o) * PAGE_SIZE;
    for(object_t* b = peer->ipc_borrows; b; b = b->next_borrow) {
        count++;
        bytes += peer_pages(b) * PAGE_SIZE;
    }
    if(count >= IPC_BUFFER_MAX_COUNT || bytes > IPC_BUFFER_MAX_BYTES)
        return IPC_MSG_LIMIT;
    ewokos_addr_t base = dl_window_find(peer, peer_size(o));
    if(!base)
        return IPC_MSG_NOMEM;
    int rc = map_range(peer, o, base, rights, o->region_first, peer_pages(o));
    if(rc)
        return rc;
    o->peer = peer;
    o->peer_base = base;
    o->next_borrow = peer->ipc_borrows;
    peer->ipc_borrows = o;
    return 0;
}

int ipc_loan_deliver(object_t* o, proc_space_t* peer, ipc_message_t* msg) {
    if(o->generation) {
        if(o->closing || !o->owner) return IPC_MSG_CLOSED;
        if(!o->peer) {
            int rc = map_peer(o, peer, o->region_rights);
            if(rc) return rc;
            o->owner->region_maps++;
        } else {
            if(o->peer != peer) return IPC_MSG_DENIED;
            o->owner->region_reuses++;
        }
        msg->type = o->region_rights == IPC_BUFFER_READ ? IPC_MSG_BORROW : IPC_MSG_BORROW_MUT;
        msg->args[0] = o->peer_base + msg->args[2];
        msg->args[1] = msg->args[2] = msg->args[3];
        msg->args[3] = o->region_rights;
        return 0;
    }
    uint32_t rights = msg->type == IPC_MSG_BORROW ? IPC_BUFFER_READ : IPC_BUFFER_RW;
    int rc = map_peer(o, peer, rights);
    if(rc) return rc;
    msg->args[0] = o->peer_base;
    msg->args[1] = o->size;
    msg->args[2] = o->pages * PAGE_SIZE;
    msg->args[3] = rights;
    return 0;
}

/* While queued, a move uses the same exclusive reservation as a loan.
 * Leave it intact on any failure so finish() restores the old mapping. */
int ipc_move_deliver(object_t** pending, proc_space_t* peer, ipc_message_t* msg) {
    object_t* o = *pending;
    int rc = check_quota(peer, o->pages * PAGE_SIZE);
    if(rc)
        return rc;
    ewokos_addr_t base = dl_window_find(peer, o->size);
    if(!base)
        return IPC_MSG_NOMEM;
    rc = map_view(peer, o, base, IPC_BUFFER_RW);
    if(rc)
        return rc;

    /* Commit under kernel_lock. No further allocation or user validation. */
    object_t** link = &o->owner->ipc_buffers;
    while(*link != o)
        link = &(*link)->next;
    *link = o->next;
    o->next = peer->ipc_buffers;
    peer->ipc_buffers = o;
    o->owner = NULL;
    o->base = base;
    o->handle = ++last_id;
    msg->args[0] = o->handle;
    *pending = NULL;
    return 0;
}

/* Runs under kernel_lock before publishing any terminal result. A queued
 * loan has no peer view. A delivered loan must lose that view first. */
int ipc_loan_end(object_t** loan) {
    object_t* o = *loan;
    if(!o)
        return 0;
    *loan = NULL;
    if(o->generation) {
        if(--o->inflight == 0 && o->closing)
            unregister_region(o);
        return 0;
    }
    detach_peer(o);
    if(!o->owner) {
        o->map_refs = 0;
        destroy(NULL, o);
        return 0;
    }
    /* No allocation is normally needed: the original leaf tables are
     * retained on all supported targets. Keep the backing remappable even
     * if a future architecture fails to reinstate the view. */
    int rc = map_view(o->owner, o, o->base, o->rights);
    o->owner = NULL;
    if(rc) {
        o->rights = 0;
        o->map_refs = 0;
    }
    return rc;
}

/* Only detached transport pages enter this bounded cache. Zero before
 * publication, even if the next consumer belongs to the same uid. */
static void* idle_pages[PX_POOL_LIMIT/PAGE_SIZE];
static unsigned idle_count;

void ipc_shared_trim(void) {
    while(idle_count) {
        kfree_page(idle_pages[--idle_count]);
        px_stats.trims++;
    }
    px_stats.pool_bytes = 0;
}

static void* take_page(void) {
    if(!idle_count) {
        px_stats.misses++;
        return kalloc_page();
    }
    px_stats.hits++;
    px_stats.pool_bytes -= PAGE_SIZE;
    return idle_pages[--idle_count];
}

/* Transport-owned pages carry no user handle until explicitly acquired. */
object_t* ipc_shared_new(unsigned size) {
    unsigned bytes = ALIGN_UP(size, PAGE_SIZE);
    if(get_free_mem_size() < bytes + 16*PAGE_SIZE) ipc_shared_trim();
    if(!size || size > IPC_BUFFER_MAX_SIZE || get_free_mem_size() < bytes + 8*PAGE_SIZE)
        return NULL;
    object_t* o = kmalloc(sizeof(*o) + bytes/PAGE_SIZE * sizeof(void*));
    if(!o) return NULL;
    memset(o, 0, sizeof(*o));
    o->size = size;
    while(o->pages < bytes/PAGE_SIZE) {
        void* page = take_page();
        if(!page) {
            destroy(NULL, o);
            return NULL;
        }
        memset(page, 0, PAGE_SIZE);
        o->backing[o->pages++] = page;
    }
    return o;
}

void ipc_shared_free(object_t* o) {
    if(get_free_mem_size() < 16*PAGE_SIZE) {
        ipc_shared_trim();
        destroy(NULL, o);
        return;
    }
    while(o->pages && idle_count < PX_POOL_LIMIT/PAGE_SIZE) {
        idle_pages[idle_count++] = o->backing[--o->pages];
        px_stats.pool_bytes += PAGE_SIZE;
    }
    destroy(NULL, o);
}

ewokos_addr_t ipc_shared_map(object_t* o, proc_space_t* space, unsigned rights) {
    ewokos_addr_t base = dl_window_find(space, o->size);
    return base && !map_view(space, o, base, rights) ? base : 0;
}

/* Only for fork: the address and permissions come from the parent view.
 * dl_window_clone copies anonymous slots, leaving IPC slots unoccupied. */
int ipc_shared_inherit(object_t* o, proc_space_t* child, ewokos_addr_t base, unsigned rights) {
    return map_view(child, o, base, rights);
}

void ipc_shared_unmap(object_t* o, proc_space_t* space, ewokos_addr_t base) {
    unmap_view(space, base, o->pages);
}

/* Reserve the queue entry before revoking the sender. No fallible operation
 * may follow a successful detach. Never export padding from the old owner. */
object_t* ipc_shared_detach(proc_space_t* space, ipc_mem_t handle,
        unsigned size, ewokos_addr_t arg, unsigned arg_size) {
    object_t** link = &space->ipc_buffers;
    while(*link && (*link)->handle != handle) link = &(*link)->next;
    object_t* o = *link;
    if(!o || o->dma_base || o->owner || o->map_refs != 1 || o->rights != IPC_BUFFER_RW ||
            size != o->size || (arg < o->base + o->pages*PAGE_SIZE && arg+arg_size > o->base))
        return NULL;
    revoke(space, o, o->pages);
    *link = o->next;
    o->next = NULL;
    unsigned used = size % PAGE_SIZE;
    if(used) memset((char*)o->backing[o->pages-1]+used, 0, PAGE_SIZE-used);
    return o;
}

int ipc_shared_adopt(object_t* o, proc_space_t* space, ipc_buffer_t* info) {
    if(check_quota(space, o->pages*PAGE_SIZE)) return IPC_MSG_LIMIT;
    ewokos_addr_t base = ipc_shared_map(o, space, IPC_BUFFER_RW);
    if(!base) return IPC_MSG_NOMEM;
    o->next = space->ipc_buffers;
    space->ipc_buffers = o;
    o->base = base;
    o->handle = ++last_id;
    o->map_refs = 1;
    o->rights = IPC_BUFFER_RW;
    *info = (ipc_buffer_t){.handle=o->handle, .addr=(void*)base,
        .capacity=o->pages*PAGE_SIZE, .size=o->size, .map_refs=1, .rights=o->rights};
    return 0;
}

/* POSIX caller buffers need a copy. Use permanent kernel aliases of the
 * very same pages, avoiding TLB invalidation on each read or write. */
void ipc_shared_io(object_t* o, unsigned pos, void* data, unsigned n, bool writing) {
    while(n) {
        unsigned part = o->size - pos;
        if(part > n) part = n;
        unsigned off = pos % PAGE_SIZE;
        if(part > PAGE_SIZE-off) part = PAGE_SIZE-off;
        void* ptr = (char*)o->backing[pos/PAGE_SIZE]+off;
        if(writing) memcpy(ptr, data, part);
        else memcpy(data, ptr, part);
        data = (char*)data + part;
        pos = (pos + part) % o->size;
        n -= part;
    }
}
