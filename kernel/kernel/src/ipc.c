#include <kernel/proc.h>
#include <kernel/cap.h>
#include <kernel/schedule.h>
#include <kernel/system.h>
#include <kernel/interrupt.h>
#include <mm/kalloc.h>
#include <mm/kmalloc.h>
#include <mm/mmu.h>
#include <kernel/kernel.h>
#include <stddef.h>
#include <kstring.h>
#include <kprintf.h>
#include <syscalls.h>
#include <dev/timer.h>

/* ======================================================================
 * Kernel-side IPC (inter-process call) machinery.
 *
 * A client proc issues a request to a server proc identified by pid +
 * call_id, passing a proto_t argument package. The kernel allocates an
 * ipc_task_t slot inside the server's ipc_server_t, delivers the request,
 * and routes the return package back to the client's ipc_res_t slot.
 *
 * Pool server modes (the worker pool section further below). Both pin
 * every request to the requesting client's core - a request NEVER
 * crosses cores:
 *  - multi_task (IPC_MULTI_TASK): requests from DIFFERENT requesters are
 *    served concurrently by a pool of worker threads inside the server
 *    proc, up to max_task_per_proc members. Requests from ONE requester
 *    are strictly serialized - at most one in flight at a time, any call
 *    kind (IPC_NON_RETURN included) - so their processing order is
 *    preserved; when no same-core worker can serve a request the client
 *    parks on the server's wait queue. The main context is never touched.
 *  - multi_core (IPC_MULTI_CORE): same worker pool machinery, but at
 *    most ONE worker per core; when the client's core already has a
 *    worker and it is busy, the request is answered with
 *    IPC_ERROR_RETRY and the requester waits by retrying from
 *    userspace - no pool wait queue is involved.
 *
 * Clients that arrive while the server is disabled/full park on the
 * server's wait queue and are woken when capacity frees up.
 * ====================================================================== */

/* legacy per-client pending-request cap (kept for the disabled buffering path) */
#define IPC_BUFFER_SIZE 32
/* max waiters woken per proc_ipc_wakeup() call to avoid wake storms */
#define IPC_WAKE_BATCH_LIMIT 2

/* ----------------------------------------------------------------------
 * Syscall-boundary validation for a caller-supplied proto_t package.
 *
 * proto_t embeds an inline buffer[] AND a nested `data` pointer, and the
 * IPC paths dereference BOTH: they read p->size / p->total_size / p->data
 * from the struct, then proto_copy() either reads `size` bytes out of
 * p->data (call, set_return) or writes up to `total_size` bytes into it
 * (get_return, get_arg). The kernel image is mapped at KERNEL_BASE in
 * every address space, so an unchecked p or p->data at/above KERNEL_BASE
 * would let a caller steer those copies into kernel memory - and the write
 * paths would become a kernel-write primitive. user_ptr_ok() is the shared
 * range predicate (see proc.c); this wraps it for the two-level shape.
 *
 * NULL p (no payload) and p->data == NULL (empty proto) are both legal:
 * every deref site skips them. Otherwise the struct and the nested buffer
 * must lie in user VA; the buffer is bounded by max(size,total_size) so the
 * read paths (size) and write paths (total_size) are both covered. The
 * inline-buffer case passes naturally: p->data == (void*)p (buffer is the
 * first member), which the struct check already placed in user VA.
 * ---------------------------------------------------------------------- */
static inline bool user_proto_ok(proc_t* proc, proto_t* p) {
    if(p == NULL)
        return true;
    if(!user_ptr_ok(proc, (ewokos_addr_t)p, sizeof(proto_t)))
        return false;
    if(p->data == NULL)
        return true;
    ewokos_addr_t n = (p->size > p->total_size) ? p->size : p->total_size;
    return user_ptr_ok(proc, (ewokos_addr_t)p->data, n);
}

/* ----------------------------------------------------------------------
 * Wait queue helpers. Clients blocked for server capacity park their
 * embedded ipc_queue_item_t (proc->ipc_wait_item) on a doubly linked
 * FIFO list inside the target server. The item lives inside the proc,
 * so no allocation is needed - but it must be unlinked from ANY server
 * queue before the proc is buried or re-queued elsewhere.
 * ---------------------------------------------------------------------- */

/* Append a waiter to the tail of the server's wait queue (FIFO order). */
static inline void ipc_waitq_link_tail(ipc_server_t* server, ipc_queue_item_t* item) {
    if(server == NULL || item == NULL)
        return;
    item->next = NULL;
    item->prev = server->wait_tail;
    if(server->wait_tail != NULL)
        server->wait_tail->next = item;
    else
        server->wait_head = item;
    server->wait_tail = item;
    item->queued = 1;
}

/* Remove a waiter from the server's wait queue (any position). */
static inline void ipc_waitq_unlink(ipc_server_t* server, ipc_queue_item_t* item) {
    if(server == NULL || item == NULL || !item->queued)
        return;
    if(item->prev != NULL)
        item->prev->next = item->next;
    else
        server->wait_head = item->next;
    if(item->next != NULL)
        item->next->prev = item->prev;
    else
        server->wait_tail = item->prev;
    item->next = NULL;
    item->prev = NULL;
    item->queued = 0;
}

/* Pop the longest-waiting item from the head of the wait queue. */
static inline ipc_queue_item_t* ipc_waitq_pop(ipc_server_t* server) {
    ipc_queue_item_t* item = NULL;
    if(server == NULL)
        return NULL;
    item = server->wait_head;
    if(item == NULL)
        return NULL;
    if(item->next != NULL)
        item->next->prev = NULL;
    else
        server->wait_tail = NULL;
    server->wait_head = item->next;
    item->next = NULL;
    item->prev = NULL;
    item->queued = 0;
    return item;
}

/*
 * Record which server proc this waiter is currently queued on, so cancel
 * paths can find it. Only applied when the item still belongs to the
 * owner's current incarnation (uuid matches both sides).
 */
static inline void ipc_wait_item_set_server(ipc_queue_item_t* item, proc_t* serv_proc) {
    if(item == NULL || item->owner == NULL)
        return;
    if(item->owner->info.uuid == item->uuid &&
            item->owner->ipc_wait_item.uuid == item->uuid) {
        item->owner->ipc_waiting_on = serv_proc;
    }
}

static inline void ipc_wait_item_clear_server(ipc_queue_item_t* item, proc_t* serv_proc) {
    if(item == NULL || item->owner == NULL)
        return;
    /*
     * Mirror proc_ipc_cancel_wait(): the queue item is embedded in
     * item->owner itself, so once this exact item is popped from
     * serv_proc's wait list we must clear owner->ipc_waiting_on
     * regardless of the owner's CURRENT uuid.
     *
     * exec() reassigns info.uuid in-place. Keeping the old uuid gate here
     * leaves owner->ipc_waiting_on pointing at serv_proc after the waiter
     * was already dequeued. A later proc_ipc_cancel_wait() on another IPC
     * path then follows that stale raw proc_t* - potentially after the
     * old server proc was buried - and dereferences freed/reused memory.
     */
    if(item->owner->ipc_waiting_on == serv_proc) {
        item->owner->ipc_waiting_on = NULL;
    }
}

/* ----------------------------------------------------------------------
 * Task queue helpers. Each server owns a fixed array of IPC_CTX_MAX
 * ipc_task_t slots. In single-task mode they form a strict FIFO ring
 * (the main context serves one request at a time); in multi_task mode
 * the slots are a plain pool grabbed/freed by uid since worker threads
 * complete requests out of order.
 * ---------------------------------------------------------------------- */

static inline bool ipc_taskq_is_empty(const ipc_server_t* server) {
    return (server == NULL || server->task_num == 0);
}

static inline bool ipc_taskq_is_full(const ipc_server_t* server) {
    return (server != NULL && server->task_num >= IPC_CTX_MAX);
}

static inline ipc_task_t* ipc_taskq_head(ipc_server_t* server) {
    if(ipc_taskq_is_empty(server))
        return NULL;
    return &server->tasks[server->task_head];
}

static inline ipc_task_t* ipc_taskq_tail_slot(ipc_server_t* server) {
    if(server == NULL || ipc_taskq_is_full(server))
        return NULL;
    return &server->tasks[server->task_tail];
}

static inline void ipc_taskq_push_tail(ipc_server_t* server) {
    if(server == NULL || ipc_taskq_is_full(server))
        return;
    server->task_tail = (uint8_t)((server->task_tail + 1) % IPC_CTX_MAX);
    server->task_num++;
}

static inline void ipc_taskq_pop_head(ipc_server_t* server) {
    if(ipc_taskq_is_empty(server))
        return;
    server->task_head = (uint8_t)((server->task_head + 1) % IPC_CTX_MAX);
    server->task_num--;
    if(server->task_num == 0) {
        server->task_head = 0;
        server->task_tail = 0;
    }
}

static inline bool ipc_taskq_is_head_slot(const ipc_server_t* server, const ipc_task_t* ipc) {
    if(server == NULL || ipc == NULL || ipc_taskq_is_empty(server))
        return false;
    return (&server->tasks[server->task_head] == ipc);
}

static inline void ipc_task_reset(ipc_task_t* ipc) {
    if(ipc == NULL)
        return;
    proto_clear(&ipc->arg_ret);
    ipc->uid = 0;
    ipc->counter = 0;
    ipc->state = IPC_IDLE;
    ipc->client_pid = 0;
    ipc->client_uuid = 0;
    ipc->client_intr = 0;
    ipc->call_id = 0;
    ipc->handler_pid = 0;
    ipc->handler_uuid = 0;
}

/*
 * Register the current proc as an IPC server. entry is the handler
 * function the server (or its workers) jumps to for each request;
 * extra_data is handed to the handler as arg1; flags select the serving
 * model (IPC_MULTI_TASK, IPC_MULTI_CORE, IPC_NON_BLOCK, ...).
 */
int32_t proc_ipc_setup(context_t* ctx, ewokos_addr_t entry, ewokos_addr_t extra_data, uint32_t flags) {
    (void)ctx;
    proc_t* cproc = get_current_proc();
    cproc->space->ipc_server.entry = entry;
    cproc->space->ipc_server.extra_data = extra_data;
    cproc->space->ipc_server.flags = flags;
    /*
     * IPC_MULTI_TASK / IPC_MULTI_CORE: the server proc itself never
     * executes ipc handlers. Every incoming request is served by a
     * kernel-spawned worker thread inside this proc, so requests run
     * concurrently and the server's main context is left untouched.
     */
    cproc->space->ipc_server.multi_task =
            ((flags & (IPC_MULTI_TASK | IPC_MULTI_CORE)) != 0);
    /*
     * Worker pool slot array, allocated for both pool modes; the pool
     * starts EMPTY - slots are filled on demand by ipc_pool_assign() as
     * requests arrive. Sizing differs by mode: IPC_MULTI_TASK gets the
     * proc's own thread limit (max_task_per_proc) as its worker budget;
     * IPC_MULTI_CORE keeps at most ONE worker per core, so the array
     * only needs _sys_info.cores slots.
     */
    ipc_server_t* server = &cproc->space->ipc_server;
    if(server->multi_task && server->pool == NULL) {
        uint32_t num = ((flags & IPC_MULTI_CORE) != 0) ?
                _sys_info.cores : _kernel_config.max_task_per_proc;
        server->pool = (ipc_pool_worker_t*)kmalloc(num*sizeof(ipc_pool_worker_t));
        memset(server->pool, 0, num*sizeof(ipc_pool_worker_t));
        server->pool_num = num;
    }
    return 0;
}

/* The server's head-of-queue task (the one served next), or NULL. */
inline ipc_task_t* proc_ipc_get_task(struct st_proc* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return NULL;
    return ipc_taskq_head(&serv_proc->space->ipc_server);
}

/* Number of in-flight ipc tasks currently held by the server. */
uint32_t proc_ipc_task_count(struct st_proc* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return 0;
    return serv_proc->space->ipc_server.task_num;
}

/*
 * Find an in-flight ipc task of the server by its uid. Needed by
 * multi_task servers where tasks complete out of order, so the queue head
 * (proc_ipc_get_task) no longer identifies a specific request.
 */
ipc_task_t* proc_ipc_find_task(struct st_proc* serv_proc, uint32_t uid) {
    if(serv_proc == NULL || serv_proc->space == NULL || uid == 0)
        return NULL;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    for(uint32_t i = 0; i < IPC_CTX_MAX; i++) {
        ipc_task_t* ipc = &server->tasks[i];
        if(ipc->uid == uid && ipc->state != IPC_IDLE)
            return ipc;
    }
    return NULL;
}

/*
 * The ipc task the CURRENT execution context is serving. In single-task
 * mode that is the owner proc's queue head (the main context is the only
 * handler); in multi_task mode only the worker thread spawned for a
 * request serves it, recorded in proc->ipc_task.
 */
ipc_task_t* proc_ipc_current_task(struct st_proc* proc) {
    if(proc == NULL || proc->space == NULL)
        return NULL;
    proc_t* owner = proc_get_proc(proc);
    if(owner == NULL || owner->space == NULL)
        return NULL;
    if(owner->space->ipc_server.multi_task)
        return proc->ipc_task;
    return proc_ipc_get_task(owner);
}

/*
 * Resolve and validate the ipc task this context may operate on for the
 * given uid (SYS_IPC_GET_ARG / SYS_IPC_SET_RETURN / SYS_IPC_END).
 */
ipc_task_t* proc_ipc_serving_task(struct st_proc* proc, uint32_t uid) {
    if(proc == NULL || uid == 0)
        return NULL;
    ipc_task_t* ipc = proc_ipc_current_task(proc);
    if(ipc == NULL ||
            ipc->uid != uid ||
            ipc->state != IPC_BUSY)
        return NULL;
    return ipc;
}

/*
 * True when this context is synchronously serving an ipc request, which
 * only happens in single-task mode where the owner proc's main context is
 * hijacked to run the handler. Such a context must not enter real sleeps
 * or blocks - the saved-state restore machine would be stranded. In
 * multi_task mode requests run in independent worker threads, so this is
 * always false.
 */
bool proc_ipc_sync_serving(struct st_proc* proc) {
    if(proc == NULL || proc->space == NULL)
        return false;
    proc_t* owner = proc_get_proc(proc);
    if(owner == NULL || owner->space == NULL ||
            owner->space->ipc_server.multi_task)
        return false;
    return (proc_ipc_get_task(owner) != NULL);
}

/* Return the uid of the server's head-of-queue task, or 0 if none. */
uint32_t proc_ipc_fetch(struct st_proc* serv_proc) {
    ipc_task_t* ipc = NULL;

    ipc = proc_ipc_get_task(serv_proc);
    if(ipc == NULL)
        return 0;
    return ipc->uid;
}

/*
 * Begin serving the server's head-of-queue task in single-task mode:
 * save the server's current context into ipc_server.saved_state (so it
 * can be restored at SYS_IPC_END), mark do_switch, and hand the cpu over
 * to the server on the requested core. IPC_LAZY requests defer the actual
 * context switch - the caller stays running and the server picks the task
 * up lazily. Returns -1 when there is nothing to serve.
 */
int32_t proc_ipc_do_task(context_t* ctx, proc_t* serv_proc, uint32_t core) {
    ipc_task_t* ipc = proc_ipc_get_task(serv_proc);
    if(ipc == NULL ||
            ipc->state == IPC_IDLE ||
            ipc->uid == 0) {
        return -1;
    }

    proc_lock_enter();
    proc_save_state(serv_proc, &serv_proc->space->ipc_server.saved_state, &serv_proc->space->ipc_server.saved_ipc_res);
    serv_proc->space->ipc_server.do_switch = true;
    serv_proc->space->ipc_server.restore_pending = 0;
    proc_lock_leave();

    if((ipc->call_id & IPC_LAZY) == 0) {
        /*
         * Cross-core dispatch must FORCE-wake a node-parked server: the
         * plain token-0 wake in proc_switch_multi_core() only latches
         * against a scoped park (proc_wakeup_by), so a server blocked in
         * proc_block_by(node) - e.g. hid_touchpadd parked on its USB host
         * node - would never run to serve this request. The client's
         * GET_RETURN retries never re-dispatch, so the read would strand
         * until the server's own node event fires (input latency). The
         * same-core branch hands the cpu over directly and bypasses the
         * latch; FORCE keeps cross-core dispatch equivalent. Stray generic
         * edges still latch, so the fork-clone park keeps its protection.
         */
        if(serv_proc->info.core != core)
            proc_wakeup_by(serv_proc, PROC_WAKE_FORCE);
        else
            proc_switch_multi_core(ctx, serv_proc, core);
    }
    return 0;
}

/* Release a task slot back to the idle pool (in-place reset, no free). */
static void ipc_free(ipc_task_t* ipc) {
    if(ipc == NULL)
        return;
    ipc_task_reset(ipc);
}

/*
 * Allocate a task slot on the server for a new request from client_proc
 * and fill it in (uid, client identity, call_id, copied argument). Picks
 * a free slot per the server's model: any free slot for multi_task, the
 * FIFO ring tail otherwise. Returns NULL when no slot is available - the
 * caller then blocks the client on the server's wait queue. On success
 * the server is armed with the IPC timeout watchdog.
 */
ipc_task_t* proc_ipc_req(proc_t* serv_proc, proc_t* client_proc, int32_t call_id, proto_t* arg) {
    ipc_server_t* server = &serv_proc->space->ipc_server;
    ipc_task_t* ipc = NULL;
    //kprintf("ipc timeout check %d\n", usec);

    proc_ipc_server_lock(server);

    if(ipc_taskq_is_full(server)) {
        proc_ipc_server_unlock(server);
        return NULL;
        /*if((usec - ipc->usec) < IPC_TIMEOUT_USEC || (ipc->call_id & IPC_NON_RETURN) == 0)
            return NULL;

        kprintf("ipc timeout check %d, c: %d, s: %d, call: %d\n", (uint32_t)(usec-ipc->usec), ipc->client_pid, serv_proc->info.pid, ipc->call_id);
        if(ipc->arg_shm_id > 0) {
            kprintf("ipc timeout c: %d, s: %d, call: %d\n", ipc->client_pid, serv_proc->info.pid, ipc->call_id);
            shm_proc_unmap_by_id(serv_proc, ipc->arg_shm_id, true);
            proc_wakeup(serv_proc->info.pid, client_proc->info.pid, (uint32_t)&client_proc->ipc_res);
        }
        */
    }
    /*
    if(client_proc->ipc_buffer_clean) //cleaning task still on
        return NULL;

    if(client_proc->ipc_buffered >= IPC_BUFFER_SIZE) {
        client_proc->ipc_buffer_clean = true;
        //kprintf("ipc buffer overflowed(%d)! c: %d, s: %d, call: %d\n", client_proc->ipc_buffered, client_proc->info.pid, serv_proc->info.pid, call_id);
        return NULL;
    }

    ipc_task_t* ipc  = (ipc_task_t*)kmalloc(sizeof(ipc_task_t));
    if(ipc == NULL)
        return NULL;
    */
    if(server->multi_task) {
        /*
         * multi_task servers serve requests concurrently in worker threads,
         * so tasks complete out of order. Use the slots as a plain pool:
         * grab any free one instead of the FIFO ring tail.
         */
        for(uint32_t i = 0; i < IPC_CTX_MAX; i++) {
            if(server->tasks[i].uid == 0) {
                ipc = &server->tasks[i];
                break;
            }
        }
        if(ipc == NULL) {
            proc_ipc_server_unlock(server);
            return NULL;
        }
    }
    else {
        ipc = ipc_taskq_tail_slot(server);
        if(ipc == NULL) {
            proc_ipc_server_unlock(server);
            return NULL;
        }
    }

    _ipc_uid++;
    ipc_task_reset(ipc);
    ipc->uid = _ipc_uid;
    ipc->state = IPC_BUSY;
    ipc->client_pid = client_proc->info.pid;
    ipc->client_uuid = client_proc->info.uuid;
    /*
     * Interrupt-originated calls get their reply in the process's dedicated
     * interrupt ipc_res (see proc_ipc_client_res). Only a process's MAIN
     * context ever runs an interrupt handler (proc_switch injects handlers
     * into TASK_TYPE_PROC contexts alone), so gate on the task type: a thread
     * calling while its process's main context happens to be inside an
     * interrupt handler is a plain task-context caller, and its reply belongs
     * in its own per-task ipc_res - exactly what proc_cur_ipc_res() selects
     * for the client's own sys_ipc_call/sys_ipc_get_return.
     */
    ipc->client_intr = (client_proc->info.type == TASK_TYPE_PROC &&
            client_proc->space != NULL &&
            client_proc->space->interrupt.state == INTR_STATE_WORKING) ? 1 : 0;
    ipc->call_id = call_id;
    ipc->counter = 0;
    if(arg != NULL && arg->data != NULL) {
        proto_copy(&ipc->arg_ret, arg->data, arg->size);
    }
    if(server->multi_task)
        server->task_num++;
    else
        ipc_taskq_push_tail(server);
    proc_ipc_server_unlock(server);
    proc_track_ipc_timeout(serv_proc);
    return ipc; 
}

/*
 * Finish and release a task slot. multi_task frees the exact slot
 * (out-of-order completion); single-task only pops when this slot is the
 * queue head, preserving FIFO. Re-arms the timeout watchdog if other
 * tasks remain in flight.
 */
void proc_ipc_close(proc_t* serv_proc, ipc_task_t* ipc) {
    ipc_server_t* server = NULL;
    if(serv_proc == NULL || ipc == NULL || serv_proc->space == NULL)
        return;
    server = &serv_proc->space->ipc_server;
    proc_untrack_ipc_timeout(serv_proc);
    proc_ipc_server_lock(server);
    if(server->multi_task) {
        /* out-of-order completion: free this exact slot */
        if(ipc->uid != 0) {
            ipc_free(ipc);
            if(server->task_num > 0)
                server->task_num--;
        }
    }
    else if(ipc_taskq_is_head_slot(server, ipc)) {
        ipc_free(ipc);
        ipc_taskq_pop_head(server);
    }
    proc_ipc_server_unlock(server);
    if(proc_ipc_task_count(serv_proc) > 0)
        proc_track_ipc_timeout(serv_proc);
}

/*
 * Complete a multi_task request from SYS_IPC_END. Claims the task and
 * resolves its client atomically under the server lock, and only when the
 * recorded handler is the calling worker: a concurrent watchdog abort
 * (timer context, another core) may already have freed the slot and had
 * it REUSED by a new request bound to a different worker - without the
 * handler check this path would tear down that live request and wake the
 * wrong client. Returns the client to wake (NULL if the task was already
 * aborted) and reports through *wake_client whether that client waits for
 * a return at all.
 */
proc_t* proc_ipc_finish_task(proc_t* serv_proc, proc_t* worker, ipc_task_t* ipc, bool* wake_client) {
    proc_t* client_proc = NULL;
    if(serv_proc == NULL || worker == NULL || ipc == NULL || serv_proc->space == NULL || wake_client == NULL)
        return NULL;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    if(!server->multi_task)
        return NULL;

    *wake_client = false;
    proc_untrack_ipc_timeout(serv_proc);
    proc_ipc_server_lock(server);
    if(ipc->uid != 0 && ipc->state != IPC_IDLE &&
            ipc->handler_pid == worker->info.pid &&
            ipc->handler_uuid == worker->info.uuid) {
        *wake_client = ((ipc->call_id & IPC_NON_RETURN) == 0);
        client_proc = proc_ipc_get_client(ipc);
        ipc_free(ipc);
        if(server->task_num > 0)
            server->task_num--;
    }
    proc_ipc_server_unlock(server);
    if(proc_ipc_task_count(serv_proc) > 0)
        proc_track_ipc_timeout(serv_proc);
    return client_proc;
}

/*
 * Abort an in-flight multi_task ipc request: reset the client's reply slot
 * (so the client's ipc_call fails instead of waiting forever), free the
 * task slot and wake the client. Used when a worker thread dies without
 * finishing the request or when the watchdog times the request out.
 */
void proc_ipc_task_abort(proc_t* serv_proc, ipc_task_t* ipc) {
    if(serv_proc == NULL || ipc == NULL || serv_proc->space == NULL)
        return;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    if(!server->multi_task)
        return;

    proc_ipc_server_lock(server);
    if(ipc->uid == 0 || ipc->state == IPC_IDLE) {
        proc_ipc_server_unlock(server);
        return;
    }

    uint32_t uid = ipc->uid;
    /*
     * Detach the worker thread from this task before freeing the slot: a
     * timed-out or abandoned worker may still reach SYS_IPC_SET_RETURN /
     * SYS_IPC_END later, and must see "no task" instead of a slot that may
     * already serve a different request.
     */
    proc_t* handler = proc_get(ipc->handler_pid);
    if(handler != NULL &&
            handler->info.uuid == ipc->handler_uuid &&
            handler->ipc_task == ipc) {
        handler->ipc_task = NULL;
    }

    proc_t* client_proc = proc_ipc_get_client(ipc);
    ipc_res_t* cres = proc_ipc_client_res(client_proc, ipc);
    if(cres != NULL && cres->uid == uid) {
        cres->uid = 0;
        cres->state = IPC_IDLE;
        proto_clear(&cres->data);
    }

    ipc_free(ipc);
    if(server->task_num > 0)
        server->task_num--;
    proc_ipc_server_unlock(server);

    if(client_proc != NULL &&
            client_proc->info.state != UNUSED &&
            client_proc->info.state != ZOMBIE) {
        proc_wakeup(client_proc);
    }
}

/* Release accepted requests as well as their reply waiters on server exit. */
void proc_ipc_clear(proc_t* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    proc_t* clients[IPC_CTX_MAX];
    uint32_t client_num = 0;
    proc_untrack_ipc_timeout(serv_proc);
    proc_ipc_server_lock(server);
    /* Pool requests can occupy noncontiguous slots; they are not a FIFO. */
    for(uint32_t i = 0; i < IPC_CTX_MAX; i++) {
        ipc_task_t* ipc = &server->tasks[i];
        if(ipc->uid == 0 || ipc->state == IPC_IDLE)
            continue;

        proc_t* handler = proc_get(ipc->handler_pid);
        if(handler != NULL && handler->info.uuid == ipc->handler_uuid &&
                handler->ipc_task == ipc)
            handler->ipc_task = NULL;

        if((ipc->call_id & IPC_NON_RETURN) == 0) {
            proc_t* client = proc_ipc_get_client(ipc);
            if(client != NULL) {
                /* Keep a reply already published by SET_RETURN. Otherwise
                 * GET_RETURN will see the removed uid and report failure. */
                ipc_res_t* res = proc_ipc_client_res(client, ipc);
                if(res != NULL && res->uid == ipc->uid &&
                        res->state != IPC_RETURN) {
                    res->uid = 0;
                    res->state = IPC_IDLE;
                    proto_clear(&res->data);
                }
                clients[client_num++] = client;
            }
        }
        ipc_free(ipc);
    }
    server->task_head = 0;
    server->task_tail = 0;
    server->task_num = 0;
    server->do_switch = false;
    server->restore_pending = 0;
    proc_ipc_server_unlock(server);

    /* Reply waiters are not on wait_head. Wake outside the server lock:
     * proc_wakeup can cancel an admission wait and acquire that lock again.
     * Teardown holds kernel_lock, so client identities remain stable here. */
    for(uint32_t i = 0; i < client_num; i++)
        proc_wakeup(clients[i]);
}

/*
 * Block a client on the server's wait queue because the server cannot
 * accept the request right now (busy/disabled/full). The re-check under
 * the server lock is what closes the finish-vs-enqueue race (see below).
 * Returns 1 when the server became available before blocking (caller
 * should retry at once), 0 after the client was actually blocked.
 */
int32_t proc_ipc_wait(context_t* ctx, struct st_proc* serv_proc, proc_t* proc) {
    if(serv_proc == NULL || proc == NULL)
        return -1;

    if(proc->ipc_waiting_on != NULL && proc->ipc_waiting_on != serv_proc)
        proc_ipc_cancel_wait(proc);

    ipc_queue_item_t* item = &proc->ipc_wait_item;
    item->owner = proc;
    item->pid = proc->info.pid;
    item->uuid = proc->info.uuid;
    proc_ipc_server_lock(&serv_proc->space->ipc_server);
    /*
     * Re-check under the same server lock used by proc_ipc_req()/wakeup().
     * Otherwise sys_ipc_call() can observe "busy", then the server finishes
     * and drains waiters before we enqueue ourselves, losing that wake edge
     * and sleeping until IPC timeout recovery fires.
     */
    if(!serv_proc->space->ipc_server.disabled &&
            !ipc_taskq_is_full(&serv_proc->space->ipc_server)) {
        proc_ipc_server_unlock(&serv_proc->space->ipc_server);
        return 1;
    }
    if(!item->queued) {
        ipc_waitq_link_tail(&serv_proc->space->ipc_server, item);
        ipc_wait_item_set_server(item, serv_proc);
    }
    proc_ipc_server_unlock(&serv_proc->space->ipc_server);
    proc->info.wait_for = serv_proc->info.pid;
    proc_block(ctx, proc);
    return 0;
}

/* ======================================================================
 * Worker pool (IPC_MULTI_TASK / IPC_MULTI_CORE): the pool starts EMPTY -
 * no worker thread exists until the first request arrives. Members are
 * spawned on demand, pinned to the requesting client's core, woken with
 * a rewritten context per request and re-parked after SYS_IPC_END instead
 * of being created/terminated for every request; a member that stays
 * parked for IPC_TASK_SELF_QUIT_TIMEOUT seconds self-terminates, draining
 * an idle pool back to empty.
 *
 * The two modes differ only in assignment policy (see ipc_pool_assign);
 * both keep every request on the requesting client's core:
 *  - IPC_MULTI_TASK: the pool grows up to max_task_per_proc members; a
 *    request that finds no same-core worker and cannot spawn parks the
 *    client on the server wait queue until one is available. A
 *    requester that already owns an in-flight task on this server is
 *    never assigned a second worker - its request parks until the
 *    earlier one completes, so one requester's requests (any call kind,
 *    IPC_NON_RETURN included) stay strictly ordered.
 *  - IPC_MULTI_CORE: at most ONE member per core; a request that finds
 *    its core's member busy is answered with IPC_ERROR_RETRY and the
 *    requester waits by retrying from userspace - no pool wait queue.
 * ====================================================================== */

/*
 * Resolve pool slot i to its live worker thread. Drops stale slots (the
 * worker died or its pid slot was reused) so a later grow can refill them.
 * Caller holds the server lock (only needed for the stale-slot write).
 */
static proc_t* ipc_pool_slot_worker(ipc_server_t* server, uint32_t i) {
    if(server->pool[i].pid <= 0)
        return NULL;
    proc_t* w = proc_get(server->pool[i].pid);
    if(w == NULL ||
            w->info.uuid != server->pool[i].uuid ||
            w->info.type != TASK_TYPE_THREAD) {
        server->pool[i].pid = 0;
        server->pool[i].uuid = 0;
        server->pool[i].idle_sec = 0;
        server->pool[i].quit = 0;
        return NULL;
    }
    return w;
}

static bool ipc_pool_is_member(ipc_server_t* server, proc_t* worker) {
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(server->pool[i].pid == worker->info.pid &&
                server->pool[i].uuid == worker->info.uuid)
            return true;
    }
    return false;
}

/*
 * Number of live pool members / register a worker in a free slot.
 * Caller holds the server lock for both. Registration failure is
 * defensive only (syscalls are serialized by kernel_lock, so a slot
 * counted free stays free); an unregistered worker still serves the one
 * request it gets and then terminates via the non-member ipc_end path.
 */
static uint32_t ipc_pool_count_locked(ipc_server_t* server) {
    uint32_t num = 0;
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(ipc_pool_slot_worker(server, i) != NULL)
            num++;
    }
    return num;
}

static bool ipc_pool_register_locked(ipc_server_t* server, proc_t* worker) {
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(ipc_pool_slot_worker(server, i) == NULL) {
            server->pool[i].pid = worker->info.pid;
            server->pool[i].uuid = worker->info.uuid;
            server->pool[i].idle_sec = 0;
            server->pool[i].quit = 0;
            return true;
        }
    }
    return false;
}

/*
 * Bind request ipc to a parked worker: rewrite its saved context so it
 * (re-)enters the server's ipc entry (arg0 = ipc uid, arg1 = extra_data)
 * on a fresh stack. proc_switch() restores exactly this context when the
 * scheduler picks the woken worker. Caller holds the server lock.
 */
static void ipc_pool_bind_locked(ipc_server_t* server, proc_t* worker, ipc_task_t* ipc) {
    /* the worker stops being idle: drop its park timestamp/quit mark */
    for(uint32_t i = 0; i < server->pool_num; i++) {
        if(server->pool[i].pid == worker->info.pid &&
                server->pool[i].uuid == worker->info.uuid) {
            server->pool[i].idle_sec = 0;
            server->pool[i].quit = 0;
            break;
        }
    }
    worker->ipc_task = ipc;
    ipc->handler_pid = worker->info.pid;
    ipc->handler_uuid = worker->info.uuid;
    /*
     * worker->ctx is also read/written by proc_switch()'s frame memcpy under
     * the proc lock (a timer-driven schedule on the worker's own core can run
     * concurrently with this bind on another core). Rewriting the saved frame
     * under only the server lock lets the two interleave and tear the 192-byte
     * context, so the worker resumes on a foreign stack at a garbage pc. Take
     * the proc lock for the frame write - lock order server->proc matches
     * proc_ipc_pool_park(), and proc_switch() never takes the server lock
     * while holding proc (proc_ipc_get_task() is lock-free), so no deadlock.
     */
    proc_lock_enter();
    worker->ctx.pc = server->entry;
    worker->ctx.lr = server->entry;
    worker->ctx.gpr[0] = ipc->uid;
    worker->ctx.gpr[1] = server->extra_data;
    worker->ctx.sp = ALIGN_DOWN(worker->thread_stack_base +
            THREAD_STACK_PAGES*PAGE_SIZE, EWOK_STACK_ALIGN) - EWOK_STACK_INIT_BIAS;
    proc_lock_leave();
}

/*
 * Scan pool slots for a parked/idle worker pinned to the given core (a
 * worker keeps its home core for its whole lifetime and requests never
 * cross cores) and bind request ipc to the first one found. Returns the
 * bound worker, or NULL when no slot holds a usable idle worker. Caller
 * holds the server lock.
 */
static proc_t* ipc_pool_pick_idle_locked(ipc_server_t* server, ipc_task_t* ipc, uint32_t core) {
    for(uint32_t i = 0; i < server->pool_num; i++) {
        proc_t* w = ipc_pool_slot_worker(server, i);
        if(w == NULL || server->pool[i].quit ||
                w->info.state != BLOCK || w->ipc_task != NULL)
            continue;
        if(w->info.core != core)
            continue;
        ipc_pool_bind_locked(server, w, ipc);
        return w;
    }
    return NULL;
}

/*
 * Any parked/idle worker in the pool pinned to the given core. Used by
 * the IPC_MULTI_TASK busy path (proc_ipc_wait_pool) to decide whether
 * the caller can retry at once instead of blocking. Caller holds the
 * server lock.
 */
static bool ipc_pool_has_idle(ipc_server_t* server, uint32_t core) {
    for(uint32_t i = 0; i < server->pool_num; i++) {
        proc_t* w = ipc_pool_slot_worker(server, i);
        if(w != NULL && !server->pool[i].quit &&
                w->info.state == BLOCK && w->ipc_task == NULL &&
                w->info.core == core)
            return true;
    }
    return false;
}

/*
 * The core's designated pool member under IPC_MULTI_CORE: a live,
 * non-retiring worker pinned to it, in ANY state (parked or serving).
 * One member per core - its presence alone suppresses further growth on
 * that core. Quit-marked members count as absent: they are already on
 * their way out and must not block the spawn of the core's next member.
 * Caller holds the server lock.
 */
static proc_t* ipc_pool_core_member_locked(ipc_server_t* server, uint32_t core) {
    for(uint32_t i = 0; i < server->pool_num; i++) {
        proc_t* w = ipc_pool_slot_worker(server, i);
        if(w != NULL && !server->pool[i].quit && w->info.core == core)
            return w;
    }
    return NULL;
}

/*
 * True when the requesting client (pid+uuid) already owns ANOTHER
 * in-flight task on this server (skip excludes the request currently
 * being assigned). The match ignores call_id, so IPC_NON_RETURN counts
 * exactly like any other call. Used by the IPC_MULTI_TASK assignment
 * policy to keep one requester's requests strictly serialized.
 * Caller holds the server lock.
 */
static bool ipc_server_client_busy_locked(ipc_server_t* server, int32_t client_pid, uint32_t client_uuid, const ipc_task_t* skip) {
    for(uint32_t i = 0; i < IPC_CTX_MAX; i++) {
        ipc_task_t* t = &server->tasks[i];
        if(t == skip)
            continue;
        if(t->uid != 0 && t->state != IPC_IDLE &&
                t->client_pid == client_pid &&
                t->client_uuid == client_uuid)
            return true;
    }
    return false;
}

/*
 * Count a client PROCESS's in-flight tasks on this server across ALL of its
 * threads (uuids). Per-thread serialization alone lets a multi-threaded
 * flood client (browser engine/JS/TLS) own one task per thread and exhaust
 * the whole worker pool, parking every unrelated client (sshd, top, X).
 * Capping per-process in-flight keeps a single process from monopolizing a
 * shared MULTI_TASK server. Caller holds the server lock.
 */
#define IPC_CLIENT_PROC_INFLIGHT_MAX 2
static uint32_t ipc_server_client_proc_count_locked(ipc_server_t* server, int32_t client_pid, const ipc_task_t* skip) {
    uint32_t n = 0;
    for(uint32_t i = 0; i < IPC_CTX_MAX; i++) {
        ipc_task_t* t = &server->tasks[i];
        if(t == skip)
            continue;
        if(t->uid != 0 && t->state != IPC_IDLE && t->client_pid == client_pid)
            n++;
    }
    return n;
}

/*
 * Hand request ipc to a pool worker on the requesting client's core -
 * a request NEVER crosses cores: first look for a parked member pinned
 * to that core, and when there is none, grow the pool with a new worker
 * pinned to that same core - under IPC_MULTI_CORE only if the core has
 * NO member at all (one member per core; its busy member must not be
 * bypassed), under IPC_MULTI_TASK only while the pool is still below
 * its max_task_per_proc budget. Growth is also bounded by free thread
 * stack slots; when nothing can be assigned the caller parks the client
 * (MULTI_TASK) or answers IPC_ERROR_RETRY (MULTI_CORE).
 *
 * Per-requester ordering: when the requesting client already owns
 * another in-flight task on this server (any call kind, IPC_NON_RETURN
 * included), NOTHING is assigned here - binding the new request to any
 * idle worker would let it run concurrently with, and finish before,
 * the earlier one. The caller parks the requester until its earlier
 * task completes, so a requester's requests are served strictly one at
 * a time in send order.
 */
static proc_t* ipc_pool_assign(proc_t* serv_proc, ipc_task_t* ipc, uint32_t core) {
    ipc_server_t* server = &serv_proc->space->ipc_server;
    proc_t* worker = NULL;

    proc_ipc_server_lock(server);
    bool no_assign = ((server->flags & IPC_MULTI_CORE) == 0) &&
            (ipc_server_client_busy_locked(server, ipc->client_pid, ipc->client_uuid, ipc) ||
             ipc_server_client_proc_count_locked(server, ipc->client_pid, ipc) >= IPC_CLIENT_PROC_INFLIGHT_MAX);
    if(!no_assign) {
        worker = ipc_pool_pick_idle_locked(server, ipc, core);
        if(worker == NULL &&
                ((server->flags & IPC_MULTI_CORE) == 0 ||
                ipc_pool_core_member_locked(server, core) == NULL)) {
            /*
             * No parked member on the client's core (and, under
             * IPC_MULTI_CORE, no member there at all): grow on demand. The
             * count check is under the lock; the spawn runs outside it (it
             * can bury zombies) and the new worker is registered + bound in
             * the next critical section. Syscalls are serialized by
             * kernel_lock, so no other grower can slip in between. When the
             * proc has no free thread slot left (its own thread limit), do
             * NOT spawn.
             */
            bool can_grow = (ipc_pool_count_locked(server) < server->pool_num) &&
                    proc_thread_stack_available(serv_proc);
            proc_ipc_server_unlock(server);
            if(can_grow) {
                worker = proc_ipc_pool_spawn(serv_proc, core);
                if(worker != NULL) {
                    proc_ipc_server_lock(server);
                    ipc_pool_register_locked(server, worker);
                    ipc_pool_bind_locked(server, worker, ipc);
                    proc_ipc_server_unlock(server);
                    proc_wakeup(worker); //BLOCK -> READY; enters the rewritten ctx
                    return worker;
                }
            }
            /* growth impossible: retry the same-core pick only (never cross cores) */
            proc_ipc_server_lock(server);
            worker = ipc_pool_pick_idle_locked(server, ipc, core);
        }
    }
    proc_ipc_server_unlock(server);

    if(worker == NULL)
        return NULL; //busy: MULTI_CORE -> client retries; MULTI_TASK -> caller parks
    proc_wakeup(worker); //BLOCK -> READY; enters the rewritten ctx
    return worker;
}

/*
 * Idle-shrink sweep (called from the 1Hz renew_kernel_sec tick): mark ONE
 * member that sat parked idle for at least IPC_TASK_SELF_QUIT_TIMEOUT
 * seconds for self-termination and wake it - the worker notices the quit
 * mark right after waking from its park and exits, releasing its proc slot
 * and thread stack. There is no persistent base set: every parked member
 * is eligible, so an idle pool drains back to its default EMPTY state and
 * a later request grows it again on demand. Runs in timer interrupt
 * context; all pool state is touched under the same server lock that
 * assignment and park use, so a worker is never quit-marked while a
 * request is being bound to it.
 */
void proc_ipc_pool_shrink(proc_t* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    if(!server->multi_task || server->entry == 0)
        return;

    proc_t* target = NULL;
    proc_ipc_server_lock(server);
    if(ipc_pool_count_locked(server) > 0) {
        for(uint32_t i = server->pool_num; i > 0; i--) {
            uint32_t idx = i - 1;
            proc_t* w = ipc_pool_slot_worker(server, idx);
            if(w == NULL || server->pool[idx].quit ||
                    w->info.state != BLOCK || w->ipc_task != NULL)
                continue;
            if(server->pool[idx].idle_sec == 0 ||
                    (_kernel_info.uptime_sec - server->pool[idx].idle_sec) < IPC_TASK_SELF_QUIT_TIMEOUT)
                continue;
            server->pool[idx].quit = 1;
            target = w;
            break; //one per second; the next tick takes the next member
        }
    }
    proc_ipc_server_unlock(server);

    if(target != NULL)
        proc_wakeup(target); //the woken worker sees the quit mark and exits
}

/*
 * IPC_MULTI_TASK busy path (IPC_MULTI_CORE never parks the client here:
 * it answers IPC_ERROR_RETRY instead). Block the client until a pool
 * worker on the client's OWN core parks (becomes idle) - requests never
 * cross cores. Same shape as the old stack-slot wait: the re-check
 * happens under the same server lock the park path flips its BLOCK
 * state with, so a worker parking right before we enqueue still wakes
 * us (the park issues proc_ipc_wakeup() after the transition). Returns
 * 1 when a same-core worker is already idle again (caller retries at
 * once), 0 after a block/wake cycle.
 */
static int32_t proc_ipc_wait_pool(context_t* ctx, proc_t* serv_proc, proc_t* proc, uint32_t core) {
    if(serv_proc == NULL || proc == NULL || serv_proc->space == NULL)
        return -1;

    if(proc->ipc_waiting_on != NULL && proc->ipc_waiting_on != serv_proc)
        proc_ipc_cancel_wait(proc);

    ipc_queue_item_t* item = &proc->ipc_wait_item;
    item->owner = proc;
    item->pid = proc->info.pid;
    item->uuid = proc->info.uuid;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    proc_ipc_server_lock(server);
    if(!server->disabled && ipc_pool_has_idle(server, core)) {
        proc_ipc_server_unlock(server);
        return 1;
    }
    if(!item->queued) {
        ipc_waitq_link_tail(server, item);
        ipc_wait_item_set_server(item, serv_proc);
    }
    proc_ipc_server_unlock(server);
    proc->info.wait_for = serv_proc->info.pid;
    proc_block(ctx, proc);
    return 0;
}

/*
 * Per-requester ordering wait (IPC_MULTI_TASK): block the requester
 * until its EARLIER in-flight task on this server completes. multi_task
 * serves one requester's requests strictly one at a time - any call
 * kind, IPC_NON_RETURN included - so request N+1 must not be assigned
 * before N finished. Same lock/re-check shape as proc_ipc_wait_pool():
 * the finish path wakes waiters through proc_ipc_wakeup() (park / end),
 * and a watchdog abort of that very task wakes this client directly, so
 * the re-check under the server lock only has to close the
 * finish-vs-enqueue race. Returns 1 when the requester is already free
 * again (caller retries at once), 0 after a block/wake cycle.
 */
static int32_t proc_ipc_wait_requester(context_t* ctx, proc_t* serv_proc, proc_t* proc) {
    if(serv_proc == NULL || proc == NULL || serv_proc->space == NULL)
        return -1;

    if(proc->ipc_waiting_on != NULL && proc->ipc_waiting_on != serv_proc)
        proc_ipc_cancel_wait(proc);

    ipc_queue_item_t* item = &proc->ipc_wait_item;
    item->owner = proc;
    item->pid = proc->info.pid;
    item->uuid = proc->info.uuid;
    ipc_server_t* server = &serv_proc->space->ipc_server;
    proc_ipc_server_lock(server);
    if(!server->disabled &&
            !ipc_server_client_busy_locked(server, proc->info.pid, proc->info.uuid, NULL)) {
        proc_ipc_server_unlock(server);
        return 1;
    }
    if(!item->queued) {
        ipc_waitq_link_tail(server, item);
        ipc_wait_item_set_server(item, serv_proc);
    }
    proc_ipc_server_unlock(server);
    proc->info.wait_for = serv_proc->info.pid;
    proc_block(ctx, proc);
    return 0;
}

/*
 * Detach proc from whichever server wait queue it is parked on (e.g. it
 * got woken by another path, or it is being re-targeted). Safe to call
 * even when proc is not queued. Clears ipc_waiting_on on success.
 */
void proc_ipc_cancel_wait(struct st_proc* proc) {
    if(proc == NULL || proc->ipc_waiting_on == NULL)
        return;
    proc_t* serv_proc = proc->ipc_waiting_on;
    if(serv_proc->space == NULL)
        return;
    ipc_queue_item_t* item = &proc->ipc_wait_item;
    proc_ipc_server_lock(&serv_proc->space->ipc_server);
    /*
     * The item is embedded in this very proc_t, so owner==proc by
     * construction. Do NOT gate the unlink on the uuid still matching:
     * exec() reassigns the uuid while a spuriously-woken waiter can still
     * be queued, and skipping the unlink then leaves the item linked in
     * the server queue with no handle left to ever remove it - a dangling
     * pointer into freed memory once the proc is buried.
     */
    if(item->queued) {
        ipc_waitq_unlink(&serv_proc->space->ipc_server, item);
    }
    if(proc->ipc_waiting_on == serv_proc)
        proc->ipc_waiting_on = NULL;
    proc_ipc_server_unlock(&serv_proc->space->ipc_server);
}

/*
 * Wake up to IPC_WAKE_BATCH_LIMIT waiters from the server's wait queue as
 * capacity frees up (bounded so one wakeup doesn't flood the server). Stale
 * or already-released waiters are skipped without consuming budget. Returns
 * the first proc actually woken (or NULL), letting the caller hand it the
 * cpu directly.
 */
proc_t* proc_ipc_wakeup(struct st_proc* serv_proc) {
    proc_t* first_woken = NULL;
    uint32_t wake_budget = 0;
    if(serv_proc == NULL)
        return NULL;

    proc_ipc_server_lock(&serv_proc->space->ipc_server);
    wake_budget = (uint32_t)(IPC_CTX_MAX - serv_proc->space->ipc_server.task_num);
    if(wake_budget > IPC_WAKE_BATCH_LIMIT)
        wake_budget = IPC_WAKE_BATCH_LIMIT;
    proc_ipc_server_unlock(&serv_proc->space->ipc_server);

    while(wake_budget > 0) {
        proc_ipc_server_lock(&serv_proc->space->ipc_server);
        ipc_queue_item_t* item = ipc_waitq_pop(&serv_proc->space->ipc_server);
        ipc_wait_item_clear_server(item, serv_proc);
        proc_ipc_server_unlock(&serv_proc->space->ipc_server);
        if(item == NULL)
            break;

        proc_t* proc = proc_get(item->pid);
        uint32_t waiter_uuid = item->uuid;

        if(proc == NULL || proc->info.uuid != waiter_uuid)
            continue;

        /*
         * Skip stale waiters that were already released by another wake
         * edge. Stopping after popping one such item leaves real blocked
         * waiters stranded behind it even though the server is idle.
         */
        if(proc->info.state != BLOCK &&
                        proc->info.state != WAIT &&
                        proc->info.state != SLEEPING) {
            continue;
        }

        proc_wakeup(proc);
        if(first_woken == NULL)
            first_woken = proc;
        wake_budget--;
    }
    return first_woken;
}

/*
 * Wake EVERY waiter on the server's wait queue (server shutting down or
 * re-enabled). Unlike proc_ipc_wakeup() there is no batch budget.
 */
void proc_ipc_wakeup_all(struct st_proc* serv_proc) {
    if(serv_proc == NULL || serv_proc->space == NULL)
        return;

    while(true) {
        proc_ipc_server_lock(&serv_proc->space->ipc_server);
        ipc_queue_item_t* item = ipc_waitq_pop(&serv_proc->space->ipc_server);
        ipc_wait_item_clear_server(item, serv_proc);
        proc_ipc_server_unlock(&serv_proc->space->ipc_server);
        if(item == NULL)
            break;
        proc_t* proc = proc_get(item->pid);
        if(proc == NULL || proc->info.uuid != item->uuid) {
            continue;
        }
        proc_wakeup(proc);
    }
}

/* ======================================================================
 * Syscall-level ipc entry points (SYS_IPC_* implementations). svc.c only
 * dispatches into these.
 * ====================================================================== */

/*
 * SYS_IPC_CALL: the client side of an ipc request. Validates the target
 * server, allocates a task slot via proc_ipc_req(), and - for single-task
 * servers - hands the cpu to the server to run the handler. For multi_task
 * servers the request is dispatched to a pool worker instead and the client
 * either returns immediately with the request uid or blocks until a worker
 * is free. ctx->gpr[0] carries the result: the request uid on success, or
 * an IPC_ERROR_* code.
 */
void proc_ipc_call(context_t* ctx, int32_t serv_pid, int32_t call_id, proto_t* arg) {
    ctx->gpr[0] = 0;

    proc_t* client_proc = get_current_proc();
    if(client_proc == NULL) { //caller was terminated while running: no valid ipc context to reply into
        ctx->gpr[0] = IPC_ERROR_NO_READY;
        return;
    }
    /* arg is a caller-owned proto_t (struct + nested data buffer) that
       proc_ipc_req() copies OUT of; reject a kernel-space payload first.
       NULL arg (no payload) is legal. */
    if(!user_proto_ok(client_proc, arg)) {
        ctx->gpr[0] = IPC_ERROR_NO_READY;
        return;
    }
    serv_pid = get_proc_pid(serv_pid);
    proc_t* serv_proc = proc_get(serv_pid);

    if(client_proc->info.pid == serv_pid) { //can't do self ipc
        printf("ipc can't call self service (client: %d, server: %d, call: 0x%x\n", client_proc->info.pid, serv_pid, call_id);
        ctx->gpr[0] = IPC_ERROR_SELF;
        return;
    }

    if(serv_proc == NULL ||
            serv_proc->space->ipc_server.entry == 0) {//no ipc service setup
        ctx->gpr[0] = IPC_ERROR_NO_READY;
        return;
    }

    /*
     * A THREAD of the server process is not "self" by pid (its pid differs
     * from the proc pid the check above compares), yet the request it issues
     * can only be answered by a worker of its own process: if every pool
     * worker is busy or blocked behind a lock the caller holds, the reply can
     * never run and the whole daemon wedges forever (observed on miyoo: a
     * vfsd pool worker lazily opening /dev/log through the VFS client stalled
     * in SYS_IPC_GET_RETURN to vfsd's own pid while holding _vfs_lock, and
     * every other worker parked on that lock). Same address space == same
     * service: reject like self ipc so the caller gets an error instead of an
     * eternal park.
     */
    if(client_proc->space != NULL && client_proc->space == serv_proc->space) {
        printf("ipc can't call own service (client: %d, server: %d, call: 0x%x\n", client_proc->info.pid, serv_pid, call_id);
        ctx->gpr[0] = IPC_ERROR_SELF;
        return;
    }

    if(serv_proc->space->ipc_server.disabled) {
        ctx->gpr[0] = IPC_ERROR_RETRY; // blocked if server disabled, should retry
        proc_ipc_wait(ctx, serv_proc, client_proc);
        return;
    }

    /*
     * Servers registered with IPC_CAP_CHECK only accept callers holding a
     * CAP_EP cap naming this server with CAP_X (CAP_ROOT bypasses). Default
     * off: unrestricted pid-based ipc keeps its historical behaviour.
     */
    if((serv_proc->space->ipc_server.flags & IPC_CAP_CHECK) != 0 &&
            !proc_cap_check_ep(client_proc, serv_pid, CAP_X)) {
        ctx->gpr[0] = IPC_ERROR_NO_READY;
        return;
    }

    if(serv_proc->space->ipc_server.multi_task) {
        /*
         * Pool server (IPC_MULTI_TASK / IPC_MULTI_CORE): the server's
         * main context is never hijacked. Requests are served by a pool
         * of worker threads inside the server proc, each running the
         * ipc entry, so requests are served concurrently. The pool
         * starts EMPTY; workers are spawned on demand, pinned to the
         * requesting client's core, parked between requests, and retired
         * after sitting idle. No interrupt-state gate here either: a
         * worker thread is an independent context and can safely run
         * while the server's main context handles an interrupt.
         *
         * Busy handling differs by flag: IPC_MULTI_CORE keeps at most
         * ONE worker per core and a busy core answers the request with
         * IPC_ERROR_RETRY right away - the requester waits by retrying
         * from userspace, no kernel wait queue involved. IPC_MULTI_TASK
         * grows up to max_task_per_proc workers and, when no same-core
         * worker is idle and no growth is possible, parks the client on
         * the server wait queue until a same-core worker parks - and a
         * requester that already owns an in-flight task here parks
         * until THAT completes instead, keeping one requester's
         * requests strictly ordered (any call kind, IPC_NON_RETURN
         * included). Requests never cross cores. Task-slot exhaustion
         * and the disabled state park the client on the wait queue in
         * both modes.
         */
        uint32_t serv_uuid = serv_proc->info.uuid;
        while(true) {
            ipc_task_t* ipc = proc_ipc_req(serv_proc, client_proc, call_id, arg);
            if(ipc == NULL) { //all task slots busy
                ctx->gpr[0] = IPC_ERROR_RETRY;
                if(proc_ipc_wait(ctx, serv_proc, client_proc) == 0)
                    /*
                     * Really blocked: schedule() already rewrote the
                     * exception frame to another proc, but the C flow
                     * still runs on THIS kernel stack until we return.
                     * Looping here would re-block an already-BLOCK proc
                     * and spin in-kernel forever while holding
                     * kernel_lock (starving core0's timer -> global
                     * freeze). Return so the eret yields the cpu; after
                     * the wake the client resumes in userspace with
                     * IPC_ERROR_RETRY and libc re-issues the call.
                     */
                    return;
            }
            else {
                proc_cur_ipc_res(client_proc)->state = IPC_BUSY;
                ctx->gpr[0] = ipc->uid;
                proc_t* worker = ipc_pool_assign(serv_proc, ipc, client_proc->info.core);
                if(worker != NULL) {
                    /*
                     * Real-time dispatch: pool workers are pinned to the
                     * requesting client's core (requests never cross
                     * cores), so the common case hands the cpu STRAIGHT
                     * to the worker thread - the request starts running
                     * now instead of after the client blocks in
                     * get_return and wins a FIFO reschedule. Worth it
                     * only when the client will wait for the reply:
                     * IPC_LAZY / IPC_NON_RETURN callers keep running and
                     * the woken worker serves asynchronously.
                     */
                    if((call_id & (IPC_LAZY | IPC_NON_RETURN)) == 0 &&
                            worker->info.core == client_proc->info.core)
                        proc_switch_multi_core(ctx, worker, client_proc->info.core);
                    return;
                }
                proc_ipc_close(serv_proc, ipc);
                ctx->gpr[0] = IPC_ERROR_RETRY; //the closed uid must not leak to the client
                if((serv_proc->space->ipc_server.flags & IPC_MULTI_CORE) != 0) {
                    /*
                     * The core's one worker is busy (or cannot be
                     * spawned right now): let the requester wait by
                     * retrying from userspace.
                     */
                    return;
                }
                /*
                 * IPC_MULTI_TASK busy, two shapes: the requester already
                 * owns an in-flight task on this server - its new request
                 * must not overtake the earlier one (per-requester
                 * ordering, IPC_NON_RETURN included), so park it until
                 * that task completes. Otherwise no same-core worker is
                 * idle and none may be spawned: park until one is.
                 * The attempt's slot is already closed above, so any task
                 * found now belongs to an earlier request of this client.
                 */
                ipc_server_t* server = &serv_proc->space->ipc_server;
                proc_ipc_server_lock(server);
                bool client_busy = ipc_server_client_busy_locked(server,
                        client_proc->info.pid, client_proc->info.uuid, NULL);
                proc_ipc_server_unlock(server);
                if(client_busy) {
                    if(proc_ipc_wait_requester(ctx, serv_proc, client_proc) == 0)
                        return; //really blocked: yield via eret, libc retries after the wake
                }
                else if(proc_ipc_wait_pool(ctx, serv_proc, client_proc, client_proc->info.core) == 0)
                    return; //really blocked: yield via eret, libc retries after the wake
            }

            /*
             * Retry-at-once path (wait returned 1: capacity freed while we
             * were enqueueing). The server may have exited meanwhile.
             * Re-resolve it by pid+uuid before touching it again.
             */
            serv_proc = proc_get(serv_pid);
            if(serv_proc == NULL ||
                    serv_proc->info.uuid != serv_uuid ||
                    serv_proc->space == NULL ||
                    !serv_proc->space->ipc_server.multi_task) {
                ctx->gpr[0] = IPC_ERROR_NO_READY;
                return;
            }
            if(serv_proc->space->ipc_server.disabled) {
                ctx->gpr[0] = IPC_ERROR_RETRY;
                if(proc_ipc_wait(ctx, serv_proc, client_proc) == 0)
                    return; //really blocked: yield via eret
            }
        }
    }

    if(serv_proc->space->interrupt.state != INTR_STATE_IDLE) {
        ctx->gpr[0] = IPC_ERROR_RETRY; // blocked if proc is on interrupt task, should retry
        proc_interrupt_wait(ctx, serv_proc, client_proc);
        return;
    }

    ipc_task_t* ipc = proc_ipc_req(serv_proc, client_proc, call_id, arg);
    if(ipc == NULL) {
        ctx->gpr[0] = IPC_ERROR_RETRY;
        proc_ipc_wait(ctx, serv_proc, client_proc);
        return;
    }

    proc_cur_ipc_res(client_proc)->state = IPC_BUSY;
    ctx->gpr[0] = ipc->uid;
    if(ipc == proc_ipc_get_task(serv_proc))
        proc_ipc_do_task(ctx, serv_proc, client_proc->info.core);
}

/*
 * SYS_IPC_GET_RETURN: the client retrieves the server's reply for the
 * request identified by uid. Blocks (returning -1) until the reply lands
 * in the client's ipc_res_t; returns -2 if the request no longer exists.
 * IPC_NON_RETURN requests carry no reply, so they return at once. If the
 * caller's buffer is too small the required size is returned instead.
 */
void proc_ipc_get_return(context_t* ctx, int32_t serv_pid, uint32_t uid, proto_t* data) {
    ctx->gpr[0] = 0;
    proc_t* client_proc = get_current_proc();
    if(uid == 0 || client_proc == NULL) {
        ctx->gpr[0] = -2;
        return;
    }
    /* data is a caller-owned proto_t the reply is copied INTO; reject a
       kernel-space target before proto_copy writes through it */
    if(!user_proto_ok(client_proc, data)) {
        ctx->gpr[0] = -2;
        return;
    }
    serv_pid = get_proc_pid(serv_pid);

    ipc_res_t* res = proc_cur_ipc_res(client_proc);
    if(res->state != IPC_RETURN) { //block retry for serv return
        proc_t* serv_proc = proc_get(serv_pid);
        /* An aborted request must not wait on an unrelated queue head,
         * including after the old server's pid has been reused. */
        ipc_task_t* ipc = proc_ipc_find_task(serv_proc, uid);
        if(ipc == NULL || proc_ipc_get_client(ipc) != client_proc) {
            ctx->gpr[0] = -2;
            return;
        }

        if((ipc->call_id & IPC_NON_RETURN) == 0) {
            ctx->gpr[0] = -1;
            /* Record the server we are parked on so BLOCK-state wait graphs
             * are observable (top reads procinfo.wait_for via vsyscall). */
            client_proc->info.wait_for = serv_pid;
            proc_block(ctx, client_proc);
            return;
        }
        return;
    }

    if(res->uid != uid) {
        ctx->gpr[0] = -2;
        return;
    }

    if(data != NULL && data->data != NULL) {
        if(data->total_size >= res->data.size)
            proto_copy(data, res->data.data, res->data.size);
        else {
            ctx->gpr[0] = res->data.size; //return ret_arg size if input pkg not big enought
            return;
        }
    }

    res->uid = 0;
    res->state = IPC_IDLE;
    proto_clear(&res->data);
}

/*
 * SYS_IPC_GET_ARG: the server reads the incoming request identified by
 * uid - who called (client_pid), the call_id, and the argument package.
 * Returns 0 on success, -1 when this context is not serving that uid, or
 * the required buffer size when the caller's buffer is too small.
 */
int32_t proc_ipc_get_arg(uint32_t uid, int32_t* ipc_info, proto_t* arg) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL ||
            cproc->space->ipc_server.entry == 0)
        return -1;
    /* ipc_info (2 ints) and arg (proto_t the request is copied INTO) are
       caller-owned; reject kernel-space targets before writing through them */
    if(!user_ptr_ok(cproc, (ewokos_addr_t)ipc_info, 2*sizeof(int32_t)))
        return -1;
    if(!user_proto_ok(cproc, arg))
        return -1;

    ipc_task_t* ipc = proc_ipc_serving_task(cproc, uid);
    if(ipc == NULL)
        return -1;

    ipc_info[0] = ipc->client_pid;
    ipc_info[1] = ipc->call_id;

    if(arg != NULL) {
        if(arg->total_size >= ipc->arg_ret.size && ipc->arg_ret.data != NULL)
            proto_copy(arg, ipc->arg_ret.data, ipc->arg_ret.size);
        else
            return ipc->arg_ret.size;
    }
    return 0;
}

/*
 * SYS_IPC_SET_RETURN: the server writes its reply for the request uid into
 * the client's ipc_res_t slot (state -> IPC_RETURN). The client is not
 * woken here; that happens at SYS_IPC_END once the task slot is released,
 * to avoid RET->END races. Ignored for IPC_NON_RETURN requests.
 */
void proc_ipc_set_return(uint32_t uid, proto_t* data) {
    proc_t* cproc = get_current_proc();
    if(cproc == NULL || cproc->space == NULL ||
            cproc->space->ipc_server.entry == 0)
        return;
    /* data is a caller-owned proto_t the reply is copied OUT of; reject a
       kernel-space source before proto_copy reads through it */
    if(!user_proto_ok(cproc, data))
        return;

    ipc_task_t* ipc = proc_ipc_serving_task(cproc, uid);
    if(ipc == NULL ||
            (ipc->call_id & IPC_NON_RETURN) != 0) {
        return;
    }

    proc_t* client_proc = proc_ipc_get_client(ipc);
    if(client_proc != NULL) {
        ipc_res_t* res = proc_ipc_client_res(client_proc, ipc);
        res->state = IPC_RETURN;
        res->uid = uid;
        if(data != NULL) {
            proto_copy(&res->data, data->data, data->size);
        }
    }
}

/*
 * multi_task SYS_IPC_END: runs in the worker thread that served the
 * request. The return data was already delivered to the client by
 * SYS_IPC_SET_RETURN; here the delivery is finished: the task slot is
 * released and the client plus any queued callers are woken. Pool workers
 * then PARK (keep their proc slot and stack, wait for the next request)
 * instead of exiting - spawning/burying a thread per request was the
 * cost this pool removes. The server's main context and saved_state are
 * never involved.
 */
static void ipc_end_multi(context_t* ctx, proc_t* worker, proc_t* serv_proc) {
    ipc_server_t* server = &serv_proc->space->ipc_server;
    /*
     * Capture and detach the served task under the server lock: the
     * watchdog abort (timer context, another core) detaches and frees the
     * same fields under this lock. Reading/clearing worker->ipc_task
     * unlocked can interleave with an abort and let proc_ipc_finish_task()
     * below observe a slot that was already freed - and possibly REUSED
     * by a new request bound to another worker.
     */
    proc_ipc_server_lock(server);
    ipc_task_t* ipc = worker->ipc_task;
    worker->ipc_task = NULL;
    bool pool_member = ipc_pool_is_member(server, worker);
    proc_ipc_server_unlock(server);

    if(ipc != NULL) {
        bool wake_return_client = false;
        proc_t* client_proc = proc_ipc_finish_task(serv_proc, worker, ipc, &wake_return_client);

        if(pool_member) {
            proc_ipc_pool_park(ctx, worker, serv_proc,
                    wake_return_client ? client_proc : NULL);
            return; //woken later with a new request context (or terminated with the server)
        }

        /*
         * Non-pool worker: release its thread stack right away instead of
         * leaving it pinned on the zombie until the funeral sweep (up to
         * 1s later). proc_free_user_stack() in the funeral guards on
         * thread_stack_base != 0, so no double free. Runs in the worker's
         * own context, so the active translation table is exactly the
         * space this stack belongs to.
         */
        if(worker->thread_stack_base != 0) {
            thread_stack_free(worker, worker->thread_stack_base);
            worker->thread_stack_base = 0;
        }

        proc_ipc_wakeup(serv_proc); //let blocked callers into the freed slot
        if(wake_return_client && client_proc != NULL)
            proc_wakeup(client_proc);
        proc_exit(ctx, worker, 0);
        return;
    }

    /*
     * No task attached to this context. For a worker thread this happens
     * when the watchdog already aborted (and detached) its timed-out
     * request. A pool member just parks again for the next request; a
     * leftover non-pool thread terminates. Userspace only ever calls
     * SYS_IPC_END from inside the ipc handler, so no unrelated thread
     * reaches this path; the main proc context still gets a no-op.
     */
    if(pool_member) {
        proc_ipc_pool_park(ctx, worker, serv_proc, NULL);
        return;
    }
    if(worker->info.type == TASK_TYPE_THREAD) {
        proc_exit(ctx, worker, 0);
    }
}

/* SYS_IPC_END */
void proc_ipc_end(context_t* ctx) {
    proc_t* cproc = get_current_proc();
    proc_t* serv_proc = proc_get_proc(cproc);
    if(serv_proc == NULL || serv_proc->space == NULL ||
            serv_proc->space->ipc_server.entry == 0)
        return;

    if(serv_proc->space->ipc_server.multi_task) {
        ipc_end_multi(ctx, cproc, serv_proc);
        return;
    }

    ipc_task_t* ipc = proc_ipc_get_task(serv_proc);
    if(ipc == NULL)
        return;

    proc_t* client_proc = proc_ipc_get_client(ipc);
    bool wake_return_client = ((ipc->call_id & IPC_NON_RETURN) == 0);
    bool throughput_mode = ((serv_proc->space->ipc_server.flags & IPC_NON_BLOCK) != 0);

    serv_proc->space->ipc_server.restore_pending = 0;
    proc_restore_state(ctx, serv_proc, &serv_proc->space->ipc_server.saved_state, &serv_proc->space->ipc_server.saved_ipc_res);

    /*
     * A server that was BLOCKed when the IPC arrived is made READY so it
     * can be re-scheduled to continue its main loop - a block has no
     * independent wakeup source and would strand the server. A SLEEPING
     * server keeps its restored state and remaining sleep_counter instead:
     * renew_sleep_counter() timer-wakes it on expiry, so serving a request
     * only pauses the sleep rather than cutting it short (e.g. xserverd's
     * frame-pacing usleep must survive a mouse-move input IPC stream).
     */
    if(serv_proc->info.state == BLOCK) {
        serv_proc->info.state = READY;
    }

    if(serv_proc->info.state == READY || serv_proc->info.state == RUNNING) {
        proc_ready(serv_proc);
    }
    proc_ipc_close(serv_proc, ipc);
    proc_ipc_wakeup(serv_proc);
    ipc_task_t* next_ipc = proc_ipc_get_task(serv_proc);
    if(wake_return_client &&
            client_proc != NULL &&
            client_proc->info.state != UNUSED &&
            client_proc->info.state != ZOMBIE) {
        /*
         * Do not wake the caller from sys_ipc_set_return() before the server
         * fully closes the current ctask. Otherwise the caller can immediately
         * issue the next ipc_call(), hit IPC_ERROR_RETRY against the still-busy
         * server slot, and spin in short RET->END races that amplify VFS
         * metadata-heavy workloads into multi-second boot tails.
         */
        proc_wakeup(client_proc);
        if(!throughput_mode && next_ipc == NULL &&
                client_proc->info.core == serv_proc->info.core) {
            proc_switch_multi_core(ctx, client_proc, serv_proc->info.core);
            return;
        }
        /* A remote caller was already woken above. Fall through to the
         * local scheduler: the restored server may still be SLEEPING/WAIT,
         * and a remote wake alone does not switch this exception frame. */
    }

    if(next_ipc != NULL) {
        proc_ipc_do_task(ctx, serv_proc, serv_proc->info.core);
        return;
    }
    schedule(ctx);
}

/*
 * SYS_IPC_DISABLE: a server stops accepting NEW requests. Refused while
 * any request is still being served so in-flight work can drain cleanly.
 * Blocked callers park on the wait queue until re-enabled.
 */
int32_t proc_ipc_disable(void) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(proc_ipc_task_count(cproc) > 0) //still serving requests (any slot/thread)
        return -1;
    cproc->space->ipc_server.disabled = true;
    return 0;
}

/*
 * SYS_IPC_ENABLE: re-open a disabled server and let the parked waiters in.
 */
void proc_ipc_enable(void) {
    proc_t* cproc = proc_get_proc(get_current_proc());
    if(!cproc->space->ipc_server.disabled)
        return;

    cproc->space->ipc_server.disabled = false;
    proc_ipc_wakeup(cproc);
}
