/*
 * proc_handlers.c - process fork/clone and block/wakeup/poll IPC handlers.
 */
#include "vfsd.h"

void do_vfs_proc_clone(int32_t pid, proto_t* in) {
    (void)pid;
    int fpid = proto_read_int(in);
    int cpid = proto_read_int(in);
    if(fpid < 0 || (uint32_t)fpid >= _max_proc_table_num ||
            cpid < 0 || (uint32_t)cpid >= _max_proc_table_num)
        return;

    bool child_dead = false;
    bool dup_wait_needed = false;
    /* inherited device fds: one synchronous FS_CMD_DUP round trip each below */
    int32_t fb_fds[MAX_OPEN_FILE_PER_PROC];
    int32_t fb_num = 0;
    /* everything this clone waits for drivers comes out of one budget */
    uint64_t since = driver_clock();
    clone_dup_ctx_t* dup_ctx = clone_dup_ctx_create();

    pthread_rwlock_wrlock(&_vfs_lock);
    if(_proc_fds_table[cpid].state == RUNNING ||
            _proc_fds_table[cpid].state == ZOMBIE) {
        uint32_t old_uuid = _proc_fds_table[cpid].uuid;
        /*
         * The child slot is about to be reused immediately. We cannot leave the
         * previous occupant queued for later async reaping, otherwise its stale
         * fds/refs survive into the reused slot and the delayed zombie task may
         * race with the new child. Reap the old slot synchronously here and drop
         * any queued zombie task for the same generation.
         */
        _proc_fds_table[cpid].state = ZOMBIE;
        remove_zombie_task(cpid, old_uuid);
        clear_zombie(cpid);
    }

    _proc_fds_table[cpid].state = RUNNING;
    _proc_fds_table[cpid].owner_pid = vfs_fd_owner_pid(cpid);
    _proc_fds_table[cpid].uuid = proc_get_uuid(cpid);
    child_dead = (_proc_fds_table[cpid].uuid == 0);
    int32_t i;
    /* Lazy fd arrays: a parent that never opened anything has NULL fds and
       nothing to inherit; otherwise materialize the child's array once.
       On OOM the child inherits no fds (logged) - fork itself already
       succeeded in the kernel, only this metadata pass degrades. */
    file_t* pfds = _proc_fds_table[fpid].fds;
    file_t* cfds = NULL;
    if(pfds != NULL) {
        cfds = vfs_fds_ensure(&_proc_fds_table[cpid]);
        if(cfds == NULL)
            klog("vfsd: clone %d->%d: fd array alloc failed, child inherits no fds\n",
                    fpid, cpid);
    }
    for(i=0; cfds != NULL && i<MAX_OPEN_FILE_PER_PROC; i++) {
        file_t *f = &pfds[i];
        vfs_node_t* node = f->node;
        if(node != NULL) {
            file_t* file = &cfds[i];
            uint32_t type = FS_BASE_TYPE(f->fsinfo.type);
            bool needs_driver_dup = (type != FS_TYPE_FILE &&
                    type != FS_TYPE_DIR &&
                    type != FS_TYPE_LINK &&
                    f->fsinfo.mount_pid > 0);
            memcpy(file, f, sizeof(file_t));
            node->refs++;
            if((f->flags & (O_WRONLY | O_RDWR)) != 0)
                node->refs_w++;
            /*
             * Fork only needs a driver-side ref when the inherited fd is
             * backed by a real mount driver. Local VFS-only nodes such as
             * pipes keep all runtime state inside vfsd itself, so they must
             * not be reported as failed "driver dup" work.
             */
            file->driver_ref = needs_driver_dup ? 1 : 0;
            if(needs_driver_dup) {
                /*
                 * Fork-time driver dups MUST land before fork() returns:
                 * a fast child (CGI fork+exec) sweeps its inherited
                 * FD_CLOEXEC fds with real FS_CMD_CLOSE round trips the
                 * instant it runs. An async dup queued on a stalled lane
                 * is not waited for, so the child's close can reach the
                 * driver FIRST and drop the last ref, destroying a socket
                 * the parent still uses (lighttpd: parent recv() on the
                 * accepted fd turns EBADF mid-CGI). Take the synchronous
                 * fallback for every inherited device fd instead; pipes
                 * keep their own sync path inside vfsd.
                 */
                if(fb_num < MAX_OPEN_FILE_PER_PROC) {
                    fb_fds[fb_num++] = i;
                }
            }
        }
    }
    pthread_rwlock_unlock(&_vfs_lock);

    /*
     * FS_CMD_DUP round-trips must happen OUTSIDE _vfs_lock: the target
     * driver may call back into vfsd, and that callback would deadlock on
     * the lock we still hold. The child's fd slot is re-validated under a
     * short read lock before each round trip.
     */
    uint32_t lost_num = 0;
    int32_t lost_mount = 0;
    int32_t lost_fd = -1;
    for(int32_t k = 0; k < fb_num; k++) {
        int32_t fd_i = fb_fds[k];
        file_t snapshot;
        int32_t mount_pid;

        pthread_rwlock_rdlock(&_vfs_lock);
        file_t* file = vfs_get_file(cpid, fd_i);
        if(file != NULL && file->node != NULL) {
            snapshot = *file;
            mount_pid = snapshot.fsinfo.mount_pid;
        } else {
            snapshot.node = NULL;
            mount_pid = 0;
        }
        pthread_rwlock_unlock(&_vfs_lock);

        if(snapshot.node == NULL)
            continue;
        int rc = vfs_driver_dup_clone(mount_pid, fpid, fd_i, cpid, fd_i, &snapshot, since);
        bool lost = (rc != 0);
        if(rc == IPC_ERROR_RETRY && !FS_IS_TYPE(snapshot.fsinfo.type, FS_TYPE_PIPE)) {
            /*
             * Not taken right now. Its lane delivers it when the driver is
             * back, behind whatever is queued there already; nobody waits
             * for that. (Not for a pipe end: see above, late is worse than
             * never there.)
             */
            pthread_rwlock_rdlock(&_vfs_lock);
            file_t* again = vfs_get_file(cpid, fd_i);
            if(again != NULL && again->node == snapshot.node)
                lost = !queue_driver_dup_job(NULL, mount_pid, fpid, fd_i, cpid, fd_i, again);
            pthread_rwlock_unlock(&_vfs_lock);
        }
        if(lost) {
            if(lost_num++ == 0) {
                lost_mount = mount_pid;
                lost_fd = fd_i;
            }
            /*
             * The +1 never reached the driver: drop the driver_ref mark so
             * clear_zombie() does not ship an unmatched FS_CMD_CLOSE at exit
             * (that would drive piped's refcount below the true descriptor
             * count and close a pipe some other holder still uses).
             */
            pthread_rwlock_wrlock(&_vfs_lock);
            file_t* recheck = vfs_get_file(cpid, fd_i);
            if(recheck != NULL && recheck->node == snapshot.node)
                recheck->driver_ref = 0;
            pthread_rwlock_unlock(&_vfs_lock);
        }
    }
    if(lost_num > 0) {
        /* one line per clone at most, and of those one a second */
        uint32_t kept = 0;
        if(driver_log_due(&kept))
            klog("vfsd: clone %d->%d: %u driver dup(s) not delivered, first mount=%d fd=%d (%u reports kept back)\n",
                    fpid, cpid, lost_num, lost_mount, lost_fd, kept);
    }

    /* sleeps/waits on the driver dup completion: never under _vfs_lock */
    if(dup_ctx != NULL) {
        if(dup_wait_needed)
            clone_dup_ctx_wait(dup_ctx, since);
        clone_dup_ctx_unref(dup_ctx);
    }
    /*
     * fork() notifies vfsd synchronously via VFS_PROC_CLONE, but process
     * create/exit lifecycle still reaches us through the polled core event
     * queue. A short-lived child can therefore already be gone when clone
     * runs, so the fd table above is materialized with uuid==0. If the
     * earlier EXIT event has already been observed, no later callback will
     * revisit this slot, leaving pipe refs/refs_w and driver refs leaked.
     * Reap the just-cloned dead child immediately.
     */
    if(child_dead) {
        pthread_rwlock_wrlock(&_vfs_lock);
        _proc_fds_table[cpid].state = ZOMBIE;
        clear_zombie(cpid);
        pthread_rwlock_unlock(&_vfs_lock);
    }
}

void do_vfs_block_words(int32_t pid, int node_id, int events) {
    if(node_id == 0)
        return;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    /*
     * ALWAYS enqueue, even if the requested event bit is currently set.
     * Skipping registration here ("event already pending, client will see
     * it") races with third parties clearing node->events between this
     * handler returning and the client's re-check in vfs_block():
     * device drivers and other userspace/device paths may consume sticky
     * bits between the registration IPC and the caller's post-register
     * visibility check. If
     * the bit vanishes in that window the client blocks while
     * registered on NO queue and nobody ever wakes it - the "unrelated
     * process hangs forever" failure mode. Registering unconditionally is
     * safe: if the client's re-check still sees the event it calls
     * VFS_UNBLOCK, which removes the entry; a leftover entry only costs one
     * spurious wakeup, and vfs_block()'s loop re-checks poll state anyway.
     */
    vfs_track_task_slot(pid);
    uint32_t uuid = proc_get_uuid(pid);
    if(uuid == 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    bool rd = (events & VFS_EVT_RD) != 0;
    bool wr = (events & VFS_EVT_WR) != 0;

    /*
     * A poll()/select() waiter can watch a single fd for both read and
     * write readiness. Read edges only wake the read queue and write edges
     * only wake the write queue, so a dual-interest waiter must live on
     * BOTH queues; registering on one alone strands the other edge and the
     * poll blocks forever. A waiter interested only in close/err/nval (no
     * RD/WR) is parked on the read queue since those events wake both.
     */
    if(rd || (!rd && !wr))
        enqueue_waiter(&node->read_wait_queue, pid, uuid, false, (uint32_t)node_id);
    if(wr)
        enqueue_waiter(&node->write_wait_queue, pid, uuid, true, (uint32_t)node_id);
    pthread_rwlock_unlock(&_vfs_lock);
}

void do_vfs_block(int32_t pid, proto_t* in) {
    int node_id = proto_read_int(in);
    int events = proto_read_int(in);
    do_vfs_block_words(pid, node_id, events);
}

void do_vfs_wakeup_words(int node_id, int events) {
    if(node_id == 0)
        return;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    do_node_wakeup(node, events);
    pthread_rwlock_unlock(&_vfs_lock);
}

void do_vfs_wakeup(int32_t pid, proto_t* in) {
    (void)pid;
    int node_id = proto_read_int(in);
    int events = proto_read_int(in);
    do_vfs_wakeup_words(node_id, events);
}

/*
 * Remove the caller's waiter from a single node's queues. A process must be
 * registered on a node ONLY while it is actually blocked waiting on it;
 * otherwise a stale entry lets an unrelated node event (e.g. tty keyboard RD)
 * spuriously wake a process now blocked elsewhere (e.g. a shell write), because
 * the kernel proc_wakeup() is unconditional and not tied to any node.
 */
void do_vfs_unblock_words(int32_t pid, int node_id) {
    if(node_id == 0)
        return;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    uint32_t uuid = proc_get_uuid(pid);
    wait_entry_t* read_waiter;
    wait_entry_t* write_waiter;
    if(uuid == 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    read_waiter = get_wait_entry(pid, false);
    write_waiter = get_wait_entry(pid, true);
    if(read_waiter != NULL && read_waiter->uuid == uuid &&
            read_waiter->queue == &node->read_wait_queue) {
        wait_queue_remove_entry(read_waiter);
    }
    if(write_waiter != NULL && write_waiter->uuid == uuid &&
            write_waiter->queue == &node->write_wait_queue) {
        wait_queue_remove_entry(write_waiter);
    }
    pthread_rwlock_unlock(&_vfs_lock);
}

void do_vfs_unblock(int32_t pid, proto_t* in) {
    int node_id = proto_read_int(in);
    do_vfs_unblock_words(pid, node_id);
}

uint32_t do_vfs_get_poll_events_words(int32_t pid, uint32_t node_id) {
    if(pid < 0 || (uint32_t)pid >= _max_proc_table_num)
        return 0;

    uint32_t events = 0;
    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node != NULL)
        events = node->events;
    pthread_rwlock_unlock(&_vfs_lock);
    return events;
}

void do_vfs_get_poll_events(int32_t pid, proto_t* in, proto_t* out) {
    uint32_t node_id = (uint32_t)proto_read_int(in);
    /* 32-byte reply word block (events in word 0): the register-fastpath
       answer shape, shared with the ipc_fast_call non-aarch64 fallback */
    ewokos_addr_t w[4] = {do_vfs_get_poll_events_words(pid, node_id), 0, 0, 0};
    PF->clear(out)->add(out, w, sizeof(w));
}

int do_vfs_clear_poll_events_words(int32_t pid, uint32_t node_id, uint32_t events) {
    if(pid < 0 || (uint32_t)pid >= _max_proc_table_num)
        return -1;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return -1;
    }
    node->events &= ~events;
    pthread_rwlock_unlock(&_vfs_lock);
    return 0;
}

void do_vfs_clear_poll_events(int32_t pid, proto_t* in, proto_t* out) {
    uint32_t node_id = (uint32_t)proto_read_int(in);
    uint32_t events = (uint32_t)proto_read_int(in);
    /* 32-byte reply word block (result in word 0), see do_vfs_get_poll_events */
    ewokos_addr_t w[4] = {
        (ewokos_addr_t)(int64_t)do_vfs_clear_poll_events_words(pid, node_id, events),
        0, 0, 0};
    PF->clear(out)->add(out, w, sizeof(w));
}
