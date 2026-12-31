/*
 * handlers.c - node/mount/fd-query IPC request handlers and the main
 * command dispatch (handle). Pipe handlers live in pipe.c, process and
 * block/poll handlers in proc_handlers.c.
 */
#include "vfsd.h"
#include <sys/stat.h>

static void do_vfs_get_by_name(int32_t pid, proto_t* in, proto_t* out) {
    (void)pid;
    PF->addi(out, 0);
    const char* name = proto_read_str(in);

    uint32_t node_id = 0;
    if(!vfs_resolve_path(name, &node_id) || node_id == 0)
        return;

    fsinfo_t info;
    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    vfs_fill_node_fsinfo(node, &info);
    pthread_rwlock_unlock(&_vfs_lock);

    PF->clear(out)->addi(out, node_id)->add(out, &info, sizeof(fsinfo_t));
}

static void do_vfs_get_by_fd(int pid, proto_t* in, proto_t* out) {
    int fd = proto_read_int(in);
    PF->addi(out, 0);

    fsinfo_t info;
    uint32_t node_id = 0;
    uint32_t fd_flags = 0;
    uint32_t fd_odid = 0;
    pthread_rwlock_rdlock(&_vfs_lock);
    file_t* file = vfs_check_fd(pid, fd);
    if(file != NULL && file->node != NULL) {
        node_id = vfs_get_node_id(file->node);
        vfs_fill_file_fsinfo(file, &info);
        fd_flags = file->flags;
        fd_odid = file->odid;
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(node_id == 0)
        return;
    PF->clear(out)->addi(out, node_id)->add(out, &info, sizeof(fsinfo_t));
    /* Optional tail (ignored by old clients): open flags and the open file
     * description id so a freshly exec'd process can restore O_APPEND and
     * share one file offset between dup'ed fds. */
    PF->addi(out, (int32_t)fd_flags)->addi(out, (int32_t)fd_odid);
}

static void do_vfs_get_by_node(int32_t pid, proto_t* in, proto_t* out) {
    PF->addi(out, 0);
    uint32_t node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;

    fsinfo_t info;
    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    /* The mounting driver needs metadata access even when a client created
     * the node with a restrictive mode such as mkstemp's 0600. This lookup
     * is part of the storage backend's operation, not the client's access. */
    if(node == NULL || (get_mount_pid(node) != vfs_fd_owner_pid(pid) &&
            vfsd_check_access(pid, &node->fsinfo, R_OK) != 0)) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    vfs_fill_node_fsinfo(node, &info);
    pthread_rwlock_unlock(&_vfs_lock);

    PF->clear(out)->addi(out, node_id)->add(out, &info, sizeof(fsinfo_t));
}

static void do_vfs_get_parent(int32_t pid, proto_t* in, proto_t* out) {
    PF->addi(out, 0);
    uint32_t node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;

    fsinfo_t info;
    uint32_t parent_id = 0;
    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    /* Backend operations can inspect the parent directly without resolving
     * a path and synchronously re-entering the same filesystem driver.
     * Regular clients need the walk too (fchdir/getcwd resolve an fd back
     * to its absolute path): grant it when the node itself is readable,
     * mirroring do_vfs_get_by_node above. */
    if(node != NULL && node->father != NULL &&
            (get_mount_pid(node) == vfs_fd_owner_pid(pid) ||
            vfsd_check_access(pid, &node->fsinfo, R_OK) == 0)) {
        parent_id = vfs_get_node_id(node->father);
        vfs_fill_node_fsinfo(node->father, &info);
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(parent_id != 0)
        PF->clear(out)->addi(out, parent_id)->add(out, &info, sizeof(fsinfo_t));
}

static void do_vfs_new_node(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    fsinfo_t info;
    if(proto_read_to(in, &info, sizeof(fsinfo_t)) != sizeof(fsinfo_t))
        return;
    vfsd_fsinfo_terminate(&info);
    uint32_t node_to_id = (uint32_t)proto_read_int(in);
    bool vfs_node_only = (bool)proto_read_int(in);
    bool vfs_write_over = (bool)proto_read_int(in);
    bool create_open = (bool)proto_read_int(in);
    procinfo_t creator;
    if(create_open && proc_info(pid, &creator) != 0)
        return;

    /*
     * The duplicate check below scans the father's kid list, so make sure
     * a lazily-loaded directory is fully mirrored first (sleeps, unlocked).
     */
    if(node_to_id > 0)
        vfs_ensure_kids_loaded(node_to_id);

    pthread_rwlock_wrlock(&_vfs_lock);

    vfs_node_t* node = NULL;
    vfs_node_t* node_to = NULL;
    if(node_to_id > 0) {
        node_to = vfs_get_node_by_id(node_to_id);
        if(node_to == NULL) {
            pthread_rwlock_unlock(&_vfs_lock);
            PF->addi(out, ENOENT);
            return;
        }

        /*
         * vfs_node_only publishes an in-memory node the caller itself serves:
         * a driver's mount point under "/", or a logged-in user's private
         * session device (xterm's /dev/xconsole<pid>). It skips the father
         * W|X check for ANY uid - /dev and / are root/sys-owned, so demanding
         * W there would stop a real user (uid > 1, e.g. misa on raspix where
         * the session actually drops privilege) from publishing its own
         * device, while uid<=1 sessions (virt) slipped through by accident.
         * The anti-hijack guarantee does NOT rest on this father check: it
         * comes from the existing-node W_OK check below (never overwrite a
         * node you don't own) plus vfsd_check_mount_access() at mount time.
         */
        if(!vfs_node_only &&
                (vfsd_check_access(pid, &node_to->fsinfo, W_OK) != 0 ||
                 vfsd_check_access(pid, &node_to->fsinfo, X_OK) != 0)) {
            pthread_rwlock_unlock(&_vfs_lock);
            PF->addi(out, EPERM);
            return;
        }

        node = vfs_find_kid_raw(node_to, info.name);
        if(node != NULL) {//existed !
            if(!vfs_write_over) {
                pthread_rwlock_unlock(&_vfs_lock);
                PF->addi(out, EEXIST);
                return;
            }
            /*
             * Overwriting an EXISTING entry replaces its whole fsinfo (type,
             * owner, mode...). vfs_node_only skips the father check above so
             * 'sys'-uid drivers can create mount points under root-owned
             * dirs, but it must never let a peer rewrite somebody else's
             * node (e.g. take ownership of /dev/tty0 and then mount over it).
             */
            if(vfsd_check_access(pid, &node->fsinfo, W_OK) != 0) {
                pthread_rwlock_unlock(&_vfs_lock);
                PF->addi(out, EPERM);
                return;
            }
        }
        else {
            vfs_write_over = false;
        }
    }

    if(node == NULL) {
        node = vfsd_new_node();
        if(node == NULL) {
            pthread_rwlock_unlock(&_vfs_lock);
            return;
        }
        if(create_open) {
            node->create_open_pid = pid;
            node->create_open_uuid = creator.uuid;
        }
    }

    info.node = vfs_get_node_id(node);
    info.mount_pid = -1;
    memcpy(&node->fsinfo, &info, sizeof(fsinfo_t));
    /*
     * FS_TYPE_PIPE nodes (mkfifo) no longer get any vfsd-side buffer: the
     * in-vfsd pipe backend has been replaced by the standalone pipe driver
     * (system/basic/drivers/piped), which only serves anonymous pipes. The
     * node is still created so paths resolve, but it has no data backend.
     */

    if(node_to != NULL && !vfs_write_over)
        vfs_add_node(pid, node_to, node);

    pthread_rwlock_unlock(&_vfs_lock);
    PF->clear(out)->addi(out, 0)->add(out, &info, sizeof(fsinfo_t));
}

/*
 * Bulk node creation used by mounting filesystems while mirroring the
 * on-disk tree into vfsd: one ipc_call per file made large rootfs mounts
 * painfully slow. Creates a batch of fresh kids under a single father in
 * one round trip and returns the assigned node ids in request order.
 * No overwrite/duplicate handling: the source is an on-disk directory
 * which cannot contain duplicate names, and skipping the per-name scan
 * also avoids an O(n^2) walk of the kid list.
 */
static void do_vfs_new_nodes(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    uint32_t node_to_id = (uint32_t)proto_read_int(in);
    int32_t num = proto_read_int(in);
    int32_t sz = 0;
    fsinfo_t* infos = (fsinfo_t*)proto_read(in, &sz);
    /* Compare in 64-bit: (int32_t)(sizeof(fsinfo_t)*num) truncates for a
     * large client-supplied num, turning the bound negative and letting the
     * loop below read infos[i] far past the proto buffer. */
    if(infos == NULL || num <= 0 || (uint64_t)sz < sizeof(fsinfo_t)*(uint64_t)num)
        return;

    pthread_rwlock_wrlock(&_vfs_lock);

    vfs_node_t* node_to = vfs_get_node_by_id(node_to_id);
    if(node_to == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, ENOENT);
        return;
    }

    if(vfsd_check_access(pid, &node_to->fsinfo, W_OK) != 0 ||
            vfsd_check_access(pid, &node_to->fsinfo, X_OK) != 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }

    uint32_t* ids = (uint32_t*)malloc(sizeof(uint32_t)*num);
    if(ids == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    for(int32_t i=0; i<num; i++) {
        vfs_node_t* node = vfsd_new_node();
        if(node == NULL) {
            free(ids);
            pthread_rwlock_unlock(&_vfs_lock);
            return;
        }
        infos[i].node = vfs_get_node_id(node);
        infos[i].mount_pid = -1;
        memcpy(&node->fsinfo, &infos[i], sizeof(fsinfo_t));
        vfsd_fsinfo_terminate(&node->fsinfo);
        vfs_add_node(pid, node_to, node);
        ids[i] = infos[i].node;
    }
    pthread_rwlock_unlock(&_vfs_lock);

    PF->clear(out)->addi(out, 0)->add(out, ids, sizeof(uint32_t)*num);
    free(ids);
}

static void do_vfs_open(int32_t pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    fsinfo_t info;
    if(proto_read_to(in, &info, sizeof(fsinfo_t)) != sizeof(fsinfo_t))
        return;

    int32_t flags = proto_read_int(in);

    int32_t res = -1;
    fsinfo_t out_info;
    bool have_info = false;
    uint32_t fd_flags = 0;
    uint32_t fd_odid = 0;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(info.node);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, ENOENT);
        return;
    }

    /* Only the explicit open(O_CREAT) transaction may use the new file's
     * requested access before its mode applies. Consume it on the creator's
     * next open, successful or not, and bind it to the process generation. */
    procinfo_t opener;
    bool create_pending = node->create_open_pid == pid &&
            proc_info(pid, &opener) == 0 &&
            node->create_open_uuid == opener.uuid;
    if(create_pending) {
        node->create_open_pid = -1;
        node->create_open_uuid = 0;
    }
    bool create_open = create_pending && (flags & O_CREAT) != 0;

    if(!create_open &&
            ((flags & O_WRONLY) != 0 || (flags & O_RDWR) != 0) &&
            vfsd_check_access(pid, &node->fsinfo, W_OK) != 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }

    /*
     * Permission checks must match the requested access mode:
     * - O_RDONLY: require read
     * - O_WRONLY: require write only
     * - O_RDWR:   require both
     *
     * The previous logic always required R_OK as well, which made pure
     * write opens fail for non-root users on write-only targets.
     */
    if(!create_open && (flags & O_WRONLY) == 0 &&
            vfsd_check_access(pid, &node->fsinfo, R_OK) != 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }

    if(!FS_IS_ANONYMOUS(node->fsinfo.type))
        res = vfsd_open(pid, node, flags);
    else {
        node = vfs_open_announimous(pid, node);
        if(node != NULL)
            res = vfsd_open(pid, node, flags);
    }

    if(res >= 0) {
        vfs_fill_node_fsinfo(node, &out_info);
        have_info = true;
        file_t* file = vfs_check_fd(pid, res);
        if(file != NULL) {
            vfs_fill_file_fsinfo(file, &out_info);
            fd_flags = file->flags;
            fd_odid = file->odid;
        }
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(res < 0) { //keep the [res][errno] error reply shape.
        PF->clear(out);
        PF->addi(out, -1)->addi(out, ENFILE);
        return;
    }

    PF->clear(out);
    PF->addi(out, res);
    if(have_info) {
        PF->add(out, &out_info, sizeof(fsinfo_t));
        PF->addi(out, (int32_t)fd_flags)->addi(out, (int32_t)fd_odid);
    }
}

static void do_vfs_close(int32_t pid, proto_t* in, proto_t* out) {
    int32_t res = 0;
    int fd = proto_read_int(in);
    if(fd < 0)
        res = -1;
    else {
        int32_t owner_hint = 0;
        if(in->offset < in->size)
            owner_hint = proto_read_int(in);
        pthread_rwlock_wrlock(&_vfs_lock);
        res = vfsd_close(pid, owner_hint, fd);
        pthread_rwlock_unlock(&_vfs_lock);
    }
    PF->clear(out)->addi(out, res);
}

/*
 * Same-process dup/dup2: only pipe fds notify the driver (piped counts
 * descriptors). The notification is synchronous so the driver ref exists
 * before the caller can close anything on this pipe; if it fails the new
 * fd's driver_ref is dropped again to keep exit-time CLOSE accounting
 * balanced.
 */
static void do_vfs_dup(int32_t pid, proto_t* in, proto_t* out) {
    int fd = proto_read_int(in);
    int32_t fdto = -1;
    file_t dup_file;
    bool have_file = false;
    int32_t owner = -1;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfsd_dup(pid, fd, &fdto);
    if(node != NULL) {
        owner = vfs_fd_owner_pid(pid);
        file_t* file = vfs_check_fd(pid, fdto);
        if(file != NULL) {
            dup_file = *file;
            have_file = true;
        }
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(node == NULL) {
        PF->addi(out, -1);
        return;
    }

    if(have_file) {
        if(vfs_driver_dup(owner, fd, owner, fdto, &dup_file) != 0)
            vfs_clear_fd_driver_ref(owner, fdto, dup_file.node);
    }

    fsinfo_t out_info;
    bool have_info = false;
    uint32_t out_flags = 0;
    uint32_t out_odid = 0;
    pthread_rwlock_rdlock(&_vfs_lock);
    file_t* file = vfs_check_fd(pid, fdto);
    if(file != NULL) {
        have_info = (vfs_fill_file_fsinfo(file, &out_info) == 0);
        out_flags = file->flags;
        out_odid = file->odid;
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(!have_info) {
        PF->addi(out, -1);
        return;
    }
    PF->addi(out, fdto)->add(out, &out_info, sizeof(fsinfo_t));
    PF->addi(out, (int32_t)out_flags)->addi(out, (int32_t)out_odid);
}

static void do_vfs_dup2(int32_t pid, proto_t* in, proto_t* out) {
    int32_t fd = proto_read_int(in);
    int32_t fdto = proto_read_int(in);
    file_t dup_file;
    bool have_file = false;
    int32_t owner = -1;
    driver_close_task_t* pipe_victim = NULL;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfsd_dup2(pid, fd, fdto, &pipe_victim);
    if(node != NULL) {
        owner = vfs_fd_owner_pid(pid);
        file_t* file = vfs_check_fd(pid, fdto);
        if(file != NULL) {
            dup_file = *file;
            have_file = true;
        }
    }
    pthread_rwlock_unlock(&_vfs_lock);

    /*
     * A pipe victim is closed synchronously BEFORE the new end's FS_CMD_DUP:
     * the dup2 overwrite is the one spot where a -1 must land before its
     * paired +1, otherwise piped's refcount transiently shows an extra live
     * descriptor. Non-pipe victims stay on the async queue (netd sockets may
     * stall; dup2 of a socket must not wedge on them). The synchronous close
     * is bounded: when the driver does not take it in time the -1 is left to
     * the driver's lane instead of being lost.
     */
    if(pipe_victim != NULL) {
        if(vfs_driver_close(pipe_victim->pid, pipe_victim->owner_pid,
                pipe_victim->fd, &pipe_victim->file) != 0)
            enqueue_driver_close_task(pipe_victim); /* takes it over */
        else
            free(pipe_victim);
    }

    if(node == NULL) {
        PF->addi(out, -1);
        return;
    }

    if(have_file) {
        if(vfs_driver_dup(owner, fd, owner, fdto, &dup_file) != 0)
            vfs_clear_fd_driver_ref(owner, fdto, dup_file.node);
    }

    fsinfo_t out_info;
    bool have_info = false;
    uint32_t out_flags = 0;
    uint32_t out_odid = 0;
    pthread_rwlock_rdlock(&_vfs_lock);
    file_t* file = vfs_check_fd(pid, fdto);
    if(file != NULL) {
        have_info = (vfs_fill_file_fsinfo(file, &out_info) == 0);
        out_flags = file->flags;
        out_odid = file->odid;
    }
    pthread_rwlock_unlock(&_vfs_lock);

    if(!have_info) {
        PF->addi(out, -1);
        return;
    }
    PF->addi(out, fdto)->add(out, &out_info, sizeof(fsinfo_t));
    PF->addi(out, (int32_t)out_flags)->addi(out, (int32_t)out_odid);
}

static void do_vfs_set_fsinfo(int32_t pid, proto_t* in, proto_t* out) {
    fsinfo_t info;
    PF->addi(out, -1);
    int res = -1;
    if(proto_read_to(in, &info, sizeof(fsinfo_t)) == sizeof(fsinfo_t)) {
        int update_kind = proto_read_int(in);
        pthread_rwlock_wrlock(&_vfs_lock);
        vfs_node_t* node = vfs_get_node_by_id(info.node);
        if(node == NULL) {
            pthread_rwlock_unlock(&_vfs_lock);
            PF->addi(out, ENOENT);
            return;
        }

        bool allowed = false;
        if(update_kind == VFS_UPDATE_DATA) {
            /* Data/state writeback is valid for the creator of a read-only
             * file and for any writer allowed by its group/other mode bits. */
            allowed = vfsd_check_owner(pid, &node->fsinfo) == 0 ||
                    vfsd_check_access(pid, &node->fsinfo, W_OK) == 0;
            info.stat.uid = node->fsinfo.stat.uid;
            info.stat.gid = node->fsinfo.stat.gid;
            info.stat.mode = node->fsinfo.stat.mode;
        }
        else if(update_kind == VFS_UPDATE_METADATA) {
            bool ownership_changed = info.stat.uid != node->fsinfo.stat.uid ||
                    info.stat.gid != node->fsinfo.stat.gid;
            allowed = ownership_changed ? vfsd_is_sys(pid) == 0 :
                    vfsd_check_owner(pid, &node->fsinfo) == 0;
        }

        if(!allowed) {
            pthread_rwlock_unlock(&_vfs_lock);
            PF->addi(out, EPERM);
            return;
        }
        if(update_kind == VFS_UPDATE_METADATA) {
            node->create_open_pid = -1;
            node->create_open_uuid = 0;
        }
        res = set_node_info(pid, node, &info);
        pthread_rwlock_unlock(&_vfs_lock);
    }
    PF->clear(out)->addi(out, res);
}

static void do_vfs_set_by_fd(int32_t pid, proto_t* in, proto_t* out) {
    int fd = proto_read_int(in);
    fsinfo_t info;
    PF->addi(out, -1);
    if(proto_read_to(in, &info, sizeof(fsinfo_t)) != sizeof(fsinfo_t))
        return;

    int32_t res = -1;
    pthread_rwlock_wrlock(&_vfs_lock);
    file_t* file = vfs_check_fd(pid, fd);
    if(file != NULL && file->node != NULL) {
        memcpy(&file->fsinfo, &info, sizeof(fsinfo_t));
        vfsd_fsinfo_terminate(&file->fsinfo);
        file->fsinfo.node = vfs_get_node_id(file->node);
        file->fsinfo.mount_pid = get_mount_pid(file->node);
        res = 0;
    }
    pthread_rwlock_unlock(&_vfs_lock);
    if(res == 0)
        PF->clear(out)->addi(out, 0);
}

static void do_vfs_get_kids(int pid, proto_t* in, proto_t* out) {
    PF->addi(out, 0);
    uint32_t node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;

    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL || vfsd_check_access(pid, &node->fsinfo, X_OK) != 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    pthread_rwlock_unlock(&_vfs_lock);

    uint32_t num = 0;
    fsinfo_t* kids = vfs_get_kids(node_id, &num);
    if(kids == NULL || num == 0)
        return;
    PF->clear(out)->addi(out, num)->add(out, kids, sizeof(fsinfo_t)*num);
    free(kids);
}

static void do_vfs_del_node(int32_t pid, proto_t* in, proto_t* out) {
    PF->addi(out, -1);
    uint32_t node_id = proto_read_int(in);
    if(node_id == 0)
        return;

    /* A worker thread's pod is its process: normalize once so the mount-owner
     * shortcut and the uid checks look at the same caller as the fd table. */
    int32_t caller = vfs_fd_owner_pid(pid);
    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    /*
     * The live root can never be deleted: _vfs_root would dangle and the
     * next path walk is a use-after-free. Every other node needs an owner:
     * root, the node's owner (creators clean up their own failed creates),
     * the filesystem serving it (unlink from a mount driver), or unlink
     * permission on the directory. Anything else could silently remove e.g.
     * /dev/null for the whole system as soon as nobody has it open.
     */
    if(node == _vfs_root) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }
    if(node->father != NULL &&
            (node->father->fsinfo.stat.mode & S_ISVTX) != 0 &&
            get_mount_pid(node) != caller) {
        procinfo_t procinfo;
        if(proc_info(caller, &procinfo) != 0 ||
                (procinfo.uid > 0 &&
                 procinfo.uid != node->father->fsinfo.stat.uid &&
                 procinfo.uid != node->fsinfo.stat.uid)) {
            pthread_rwlock_unlock(&_vfs_lock);
            PF->addi(out, EPERM);
            return;
        }
    }
    if(vfsd_check_owner(caller, &node->fsinfo) != 0 &&
            get_mount_pid(node) != caller &&
            (node->father == NULL ||
             vfsd_check_access(caller, &node->father->fsinfo, W_OK) != 0)) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }
    int res = vfsd_del_node(node);
    pthread_rwlock_unlock(&_vfs_lock);
    PF->clear(out)->addi(out, res);
}

static void do_vfs_get_node_refs(int32_t pid, proto_t* in, proto_t* out) {
    (void)pid;
    PF->addi(out, -1);
    uint32_t node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;
    pthread_rwlock_rdlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }
    int32_t refs = (int32_t)node->refs;
    int32_t refs_w = (int32_t)node->refs_w;
    pthread_rwlock_unlock(&_vfs_lock);
    PF->clear(out)->addi(out, 0)->addi(out, refs)->addi(out, refs_w);
}

static void do_vfs_mount(int32_t pid, proto_t* in, proto_t* out) {
    uint32_t node_to_id;
    uint32_t node_id;

    PF->addi(out, -1);
    node_to_id = (uint32_t)proto_read_int(in);
    if(node_to_id == 0)
        return;
    node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;

    const char* desc = proto_read_str(in);

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node_to = vfs_get_node_by_id(node_to_id);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node_to == NULL || node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    if(vfsd_check_mount_access(pid, node_to) != 0) {
        pthread_rwlock_unlock(&_vfs_lock);
        PF->addi(out, EPERM);
        return;
    }

    /* report the real outcome: a client told "0" for a refused mount goes on
     * serving a node that is not in the namespace */
    int32_t res = vfsd_mount(pid, node_to, node, desc);
    pthread_rwlock_unlock(&_vfs_lock);
    PF->clear(out)->addi(out, res);
}

static void do_vfs_umount(int32_t pid, proto_t* in) {
    uint32_t node_id = (uint32_t)proto_read_int(in);
    if(node_id == 0)
        return;

    pthread_rwlock_wrlock(&_vfs_lock);
    vfs_node_t* node = vfs_get_node_by_id(node_id);
    if(node == NULL) {
        pthread_rwlock_unlock(&_vfs_lock);
        return;
    }

    vfsd_umount(pid, node);
    pthread_rwlock_unlock(&_vfs_lock);
}

static void do_vfs_get_mount_by_id(proto_t* in, proto_t* out) {
    mount_t mount;
    pthread_rwlock_rdlock(&_vfs_lock);
    int32_t res = vfsd_get_mount_by_id(proto_read_int(in), &mount);
    pthread_rwlock_unlock(&_vfs_lock);
    if(res != 0) {
        /* pass FS_MOUNT_ITER_END through: scanners stop on it, while -1
         * (free slot inside the table) only skips one id */
        PF->addi(out, res);
        return;
    }
    PF->addi(out, 0)->add(out, &mount, sizeof(mount_t));
}

void handle(int pid, int cmd, proto_t* in, proto_t* out, void* p) {
    (void)p;
    if(pid < 0)
        return;
    vfs_drain_driver_kids_results();

    switch(cmd) {
    case VFS_NEW_NODE:
        do_vfs_new_node(pid, in, out);
        break;
    case VFS_NEW_NODES:
        do_vfs_new_nodes(pid, in, out);
        break;
    case VFS_OPEN:
        do_vfs_open(pid, in, out);
        break;
    /* VFS_PIPE_OPEN/VFS_PIPE_WRITE/VFS_PIPE_READ ids are intentionally kept
     * unused (no case here): anonymous pipes now live entirely inside the
     * standalone pipe driver, and reusing the ids would shift the protocol. */
    case VFS_DUP:
        do_vfs_dup(pid, in, out);
        break;
    case VFS_DUP2:
        do_vfs_dup2(pid, in, out);
        break;
    case VFS_CLOSE:
        do_vfs_close(pid, in, out);
        break;
    case VFS_GET_BY_NAME:
        do_vfs_get_by_name(pid, in, out);
        break;
    case VFS_GET_BY_NODE:
        do_vfs_get_by_node(pid, in, out);
        break;
    case VFS_GET_PARENT:
        do_vfs_get_parent(pid, in, out);
        break;
    case VFS_GET_NODE_REFS:
        do_vfs_get_node_refs(pid, in, out);
        break;
    case VFS_GET_BY_FD:
        do_vfs_get_by_fd(pid, in, out);
        break;
    case VFS_SET_FSINFO:
        do_vfs_set_fsinfo(pid, in, out);
        break;
    case VFS_DEL_NODE:
        do_vfs_del_node(pid, in, out);
        break;
    case VFS_MOUNT:
        do_vfs_mount(pid, in, out);
        break;
    case VFS_UMOUNT:
        do_vfs_umount(pid, in);
        break;
    case VFS_GET_KIDS:
        do_vfs_get_kids(pid, in, out);
        break;
    case VFS_GET_MOUNT_BY_ID:
        do_vfs_get_mount_by_id(in, out);
        break;
    /* process lifecycle is reported by core alone: from anyone else these
     * would hand out or wipe another process's descriptors */
    case VFS_PROC_CLONE:
        if(pid != get_cored_pid())
            break;
        do_vfs_proc_clone(pid, in);
        break;
    case VFS_PROC_EXIT:
        if(pid != get_cored_pid())
            break;
        do_vfs_proc_exit(pid, in);
        break;
    case VFS_BLOCK:
        do_vfs_block(pid, in);
        break;
    case VFS_WAKEUP:
        do_vfs_wakeup(pid, in);
        break;
    case VFS_UNBLOCK:
        do_vfs_unblock(pid, in);
        break;
    case VFS_GET_POLL_EVENTS:
        do_vfs_get_poll_events(pid, in, out);
        break;
    case VFS_CLEAR_POLL_EVENTS:
        do_vfs_clear_poll_events(pid, in, out);
        break;
    case VFS_SET_BY_FD:
        do_vfs_set_by_fd(pid, in, out);
        break;
    default:
        break;
    }
}

/*
 * Register-fastpath entry: the wait-queue control calls are pure scalar
 * (node id + event bits), so they ride IPC_FAST with zero payload copy.
 * BLOCK/WAKEUP/UNBLOCK are fire-and-forget (IPC_NON_RETURN, no reply);
 * GET/CLEAR_POLL_EVENTS answer in reply word 0. Everything else keeps the
 * legacy proto flow above (single-copy / folded-wait applies there).
 */
void handle_fast(uint32_t uid, void* p,
        ewokos_addr_t w0, ewokos_addr_t w1, ewokos_addr_t w2, ewokos_addr_t w3,
        int32_t call_id, int32_t client_pid) {
    (void)p; (void)w2; (void)w3;
    if(client_pid < 0)
        return;
    vfs_drain_driver_kids_results();

    ewokos_addr_t out[4] = {0, 0, 0, 0};
    switch(call_id & IPC_NON_RETURN_MASK & ~IPC_FAST & ~IPC_FAST_BUF) {
    case VFS_BLOCK:
        do_vfs_block_words(client_pid, (int)w0, (int)w1);
        break;
    case VFS_WAKEUP:
        do_vfs_wakeup_words((int)w0, (int)w1);
        break;
    case VFS_UNBLOCK:
        do_vfs_unblock_words(client_pid, (int)w0);
        break;
    case VFS_GET_POLL_EVENTS:
        out[0] = do_vfs_get_poll_events_words(client_pid, (uint32_t)w0);
        break;
    case VFS_CLEAR_POLL_EVENTS:
        out[0] = (ewokos_addr_t)(int64_t)do_vfs_clear_poll_events_words(
                client_pid, (uint32_t)w0, (uint32_t)w1);
        break;
    default:
        break;
    }
    if((call_id & IPC_NON_RETURN) == 0)
        ipc_fast_reply(uid, out[0], out[1], out[2], out[3]);
    ipc_serv_fast_end();
}
