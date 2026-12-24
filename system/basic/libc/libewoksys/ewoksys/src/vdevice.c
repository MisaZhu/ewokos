#include <ewoksys/vdevice.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/vfs.h>
#include <ewoksys/ipc.h>
#include <ewoksys/ipc_serv.h>
#include <ewoksys/klog.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/errno.h>
#include <sys/shm.h>
#include <sys/stat.h>
#include <ewoksys/shm.h>
#include <ewoksys/proc.h>
#include <ewoksys/syscall.h>
#include <ewoksys/signal.h>
#include <ewoksys/hashmap.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

static map_t  _files_hash = NULL;
/*
 * Serializes every access to _files_hash and the fsinfo_t entries it owns.
 * IPC_MULTI_TASK servers dispatch requests on concurrent kernel workers, so
 * the per-fd file cache must behave like a thread-safe table. The lock is a
 * leaf: never perform IPC (vfs_get_by_node etc.) while holding it.
 */
static pthread_mutex_t _files_lock;
static pthread_mutex_t _shm_lock;
static fsinfo_t* file_add(int fd, int pid, fsinfo_t* info);
static int do_remount(vdevice_t* dev, const char* mnt_point, int type, int mode);

static void device_init(vdevice_t* dev) {
    (void)dev;
    _files_hash = hashmap_new(0);
    pthread_mutex_init(&_files_lock, NULL);
    pthread_mutex_init(&_shm_lock, NULL);
}

#define FILE_KEY_LEN 64
static inline const char* file_hash_key(char* key, int fd, int pid, ewokos_addr_t node) {
    snprintf(key, FILE_KEY_LEN, "%x:%x:%llx", fd, pid,
            (unsigned long long)node);
    return key;
}

static inline int file_owner_pid(int pid) {
    return proc_getpid_or_raw(pid);
}

/* callers must hold _files_lock */
static fsinfo_t* file_get_cache(int fd, int pid, ewokos_addr_t node) {
    fsinfo_t* info = NULL;
    char key[FILE_KEY_LEN];
    hashmap_get(_files_hash, file_hash_key(key, fd, pid, node), (void**)&info);
    return info;
}

typedef struct {
    int pid;
    ewokos_addr_t node;
    fsinfo_t* info;
} file_clone_lookup_t;

static int file_find_same_owner_node(map_t in, const char* key, any_t value, any_t arg) {
    (void)in;
    fsinfo_t* info = (fsinfo_t*)value;
    file_clone_lookup_t* lookup = (file_clone_lookup_t*)arg;
    unsigned int fd_key = 0;
    unsigned int pid_key = 0;
    unsigned long long node_key = 0;

    if(info == NULL || lookup == NULL)
        return MAP_OK;
    if(sscanf(key, "%x:%x:%llx", &fd_key, &pid_key, &node_key) != 3)
        return MAP_OK;
    if((int)pid_key != lookup->pid || (ewokos_addr_t)node_key != lookup->node)
        return MAP_OK;

    lookup->info = info;
    return 1;
}

/* callers must hold _files_lock */
static fsinfo_t* file_clone_same_owner_node(int fd, int pid, ewokos_addr_t node) {
    file_clone_lookup_t lookup;
    lookup.pid = pid;
    lookup.node = node;
    lookup.info = NULL;
    hashmap_iterate(_files_hash, file_find_same_owner_node, &lookup);
    if(lookup.info == NULL)
        return NULL;
    return file_add(fd, pid, lookup.info);
}

/* callers must hold _files_lock */
static fsinfo_t* file_add(int fd, int pid, fsinfo_t* info) {
    char key_buf[FILE_KEY_LEN];
    pid = file_owner_pid(pid);
    const char* key = file_hash_key(key_buf, fd, pid, info->node);

    /* Reuse the entry when the same fd is registered again, otherwise the
     * previous fsinfo is dropped on the floor on every re-open. */
    fsinfo_t* ret = NULL;
    hashmap_get(_files_hash, key, (void**)&ret);
    if(ret == NULL) {
        ret = (fsinfo_t*)malloc(sizeof(fsinfo_t));
        if(ret == NULL)
            return NULL;
        if(hashmap_put(_files_hash, key, ret) != MAP_OK) {
            free(ret);
            return NULL;
        }
    }
    memcpy(ret, info, sizeof(fsinfo_t));
    return ret;
}

typedef struct {
        ewokos_addr_t node;
        int count;
} file_count_lookup_t;

static int file_count_same_node(map_t in, const char* key, any_t value, any_t arg) {
        (void)in;
        (void)key;
        fsinfo_t* info = (fsinfo_t*)value;
        file_count_lookup_t* lookup = (file_count_lookup_t*)arg;

        if(info == NULL || lookup == NULL)
                return MAP_OK;
        if(info->node == lookup->node)
                lookup->count++;
        return MAP_OK;
}

int vdevice_count_node_refs(ewokos_addr_t node) {
    file_count_lookup_t lookup;

    if(node == 0 || _files_hash == NULL)
        return 0;
    lookup.node = node;
    lookup.count = 0;
    pthread_mutex_lock(&_files_lock);
    hashmap_iterate(_files_hash, file_count_same_node, &lookup);
    pthread_mutex_unlock(&_files_lock);
    return lookup.count;
}

/* callers must hold _files_lock */
static void file_del(int fd, int pid, ewokos_addr_t node) {
    char key_buf[FILE_KEY_LEN];
    pid = file_owner_pid(pid);
    fsinfo_t* info = NULL;
    const char* key = file_hash_key(key_buf, fd, pid, node);
    hashmap_get(_files_hash, key, (void**)&info);
    if(info == NULL)
        return;

    hashmap_remove(_files_hash, key);
    free(info);
}

/*
 * Copy-out lookup used by the request handlers: fills the caller's stack
 * fsinfo_t so a concurrent do_close()/file_del() on another worker thread
 * can never free the entry from under this handler. The vfsd lookup
 * fallback runs outside the lock (it is an IPC round-trip).
 *
 * The server-side entry is authoritative: it was created by do_open() and
 * kept in sync by dev_update_file(). Do NOT overwrite it with the
 * client-supplied blob — for anonymous single-node devices (e.g. /dev/net0)
 * a client blob can hold a sibling fd's private state, which would poison
 * this entry and make close/read/write operate on the wrong instance.
 */
static int dev_fetch_file_seeded(int fd, int pid, ewokos_addr_t node, const fsinfo_t* seed, fsinfo_t* out) {
    pid = file_owner_pid(pid);

    pthread_mutex_lock(&_files_lock);
    fsinfo_t* info = file_get_cache(fd, pid, node);
    if(info == NULL && seed != NULL)
        info = file_add(fd, pid, (fsinfo_t*)seed);
    if(info == NULL)
        info = file_clone_same_owner_node(fd, pid, node);
    if(info != NULL) {
        memcpy(out, info, sizeof(fsinfo_t));
        pthread_mutex_unlock(&_files_lock);
        return 0;
    }
    pthread_mutex_unlock(&_files_lock);

    fsinfo_t i;
    if(vfs_get_by_node(node, &i) != 0)
        return -1;

    pthread_mutex_lock(&_files_lock);
    info = file_get_cache(fd, pid, node); /* re-check: raced with another worker */
    if(info == NULL)
        info = file_add(fd, pid, &i);
    if(info == NULL) {
        pthread_mutex_unlock(&_files_lock);
        return -1;
    }
    memcpy(out, info, sizeof(fsinfo_t));
    pthread_mutex_unlock(&_files_lock);
    return 0;
}

static int dev_fetch_file(int fd, int pid, ewokos_addr_t node, fsinfo_t* out) {
    return dev_fetch_file_seeded(fd, pid, node, NULL, out);
}

/*
 * Legacy pointer API kept for single-task drivers; the returned entry is
 * only stable while no concurrent close can drop it. Multi-task request
 * handlers use the dev_fetch_file*() copy variants instead.
 */
fsinfo_t* dev_get_file(int fd, int pid, ewokos_addr_t node) {
    pid = file_owner_pid(pid);

    pthread_mutex_lock(&_files_lock);
    fsinfo_t* info = file_get_cache(fd, pid, node);
    if(info == NULL)
        info = file_clone_same_owner_node(fd, pid, node);
    pthread_mutex_unlock(&_files_lock);
    if(info != NULL)
        return info;

    fsinfo_t i;
    if(vfs_get_by_node(node, &i) != 0)
        return NULL;

    pthread_mutex_lock(&_files_lock);
    info = file_get_cache(fd, pid, node);
    if(info == NULL)
        info = file_add(fd, pid, &i);
    pthread_mutex_unlock(&_files_lock);
    return info;
}

int dev_update_file(int fd, int from_pid, fsinfo_t* finfo) {
    if(finfo == NULL)
        return -1;
    /* insert-or-overwrite: net effect matches the old lookup+memcpy */
    pthread_mutex_lock(&_files_lock);
    fsinfo_t* info = file_add(fd, from_pid, finfo);
    pthread_mutex_unlock(&_files_lock);
    return (info == NULL) ? -1 : 0;
}

static void do_open(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int oflag;
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    int32_t caller_info_size = 0;
    fsinfo_t* caller_info = (fsinfo_t*)proto_read(in, &caller_info_size);
    oflag = proto_read_int(in);

    if(caller_info != NULL &&
            (caller_info_size != (int32_t)sizeof(fsinfo_t) || caller_info->node != node))
        caller_info = NULL;

    fsinfo_t info;
    if(vfs_get_by_node(node, &info) != 0) {
        /* The caller already owns the fsinfo returned by VFS_OPEN, so trust it
         * rather than failing the open when the vfsd lookup does not answer. */
        if(caller_info == NULL) {
            PF->addi(out, -1)->addi(out, ENOENT);
            return;
        }
        memcpy(&info, caller_info, sizeof(fsinfo_t));
    }

    if((oflag & O_WRONLY) != 0 && vfs_check_access(from_pid, &info, W_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }

    /*
     * Mirror VFS open permission semantics: pure write-only opens must not be
     * rejected just because the caller lacks read permission.
     */
    if((oflag & O_WRONLY) == 0 && vfs_check_access(from_pid, &info, R_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    
    int res = 0;
    if(fd >= 0 && dev != NULL && dev->open != NULL) {
        if(dev->open(dev, fd, from_pid, &info, oflag, p) != 0)
            res = -1;
    }
    PF->addi(out, res);
    if(res == 0) {
        pthread_mutex_lock(&_files_lock);
        file_add(fd, from_pid, &info);
        pthread_mutex_unlock(&_files_lock);
        PF->add(out, &info, sizeof(fsinfo_t));
    }
    else
        PF->addi(out, errno);
}

static void do_close(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    //all close ipc are from vfsd proc, so read owner pid for real owner.
    (void)out;
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t* fsinfo = proto_read(in, NULL); //blob only advances the cursor, never trusted below
    int close_pid = proto_read_int(in);
    int owner_pid = proto_read_int(in);
    if(close_pid > 0) {
        int vfsd_pid = get_vfsd_pid(); //from vfsd for proc exit closing.
        if(vfsd_pid == from_pid) {
            from_pid = close_pid;
        }
    }
    if(owner_pid <= 0)
        owner_pid = from_pid;
    owner_pid = file_owner_pid(owner_pid);
    (void)fsinfo;

    /*
     * Only the device-side per-fd entry is authoritative for close: it was
     * created by do_open()/do_dup() and kept in sync by dev_update_file().
     * A close must NEVER fall back to node-level resurrection
     * (dev_fetch_file()'s vfs_get_by_node path): a stale/duplicate
     * FS_CMD_CLOSE arrives after file_del() already dropped the entry (the
     * fire-and-forget VFS_CLOSE races with vfsd's zombie cleanup, which can
     * re-ship a close for the same fd), and resurrecting the entry would run
     * dev->close() twice for one descriptor, double-decrementing the
     * driver's refcount (piped destroyed the pipe early; netd dropped a live
     * connection). No entry means this server holds no state for the fd, so
     * skip the device close entirely: there is nothing to release.
     *
     * Lookup and delete are one locked section so that two closes racing on
     * the same (fd, owner, node) claim the entry exactly once.
     */
    fsinfo_t finfo;
    bool has_info = false;
    pthread_mutex_lock(&_files_lock);
    fsinfo_t* info = file_get_cache(fd, owner_pid, node);
    if(info != NULL) {
        memcpy(&finfo, info, sizeof(fsinfo_t));
        has_info = true;
        file_del(fd, owner_pid, node);
    }
    pthread_mutex_unlock(&_files_lock);

    if(has_info && dev != NULL && dev->close != NULL) {
        dev->close(dev, fd, owner_pid, node, &finfo, p);
    }
}

static void do_dup(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)out;
    int from_fd = proto_read_int(in);
    int dup_fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t* fsinfo = proto_read(in, NULL);
    int from_owner_pid = proto_read_int(in);
    int dup_owner_pid = proto_read_int(in);

    if(dev != NULL && dev->dup != NULL) {
        dev->dup(dev, from_fd, from_owner_pid, dup_fd, dup_owner_pid, node, fsinfo, p);
    }
    /*
     * Keep the device-side per-fd cache aligned with VFS dup/dup2/fork
     * semantics. Anonymous devices like /dev/net0 carry fd-private data in
     * fsinfo.data, so falling back to node-level lookup on the first access of
     * the duplicated fd would lose the socket instance binding.
     */
    pthread_mutex_lock(&_files_lock);
    file_del(dup_fd, dup_owner_pid, node);
    if(fsinfo != NULL) {
        file_add(dup_fd, dup_owner_pid, fsinfo);
    }
    pthread_mutex_unlock(&_files_lock);
    (void)from_pid;
}

#define READ_BUF_SIZE 32
/* Large shm-backed writes on x86 can DMA straight from the physically
   contiguous shm segment through dev->write_phys, skipping the bounce copy. */
#define SHM_DMA_WRITE_MIN (64 * 1024)

/*
 * Server-side shm mapping cache.
 *
 * The client (devcmd.c dev_read/dev_write) now reuses a stable shm_id per fd,
 * so instead of shmat()+shmdt() on every read/write - each a page map/unmap
 * with a global TLB flush in the kernel - we map a segment once and keep it.
 * A small LRU bounds the number of live mappings; evicting shmdt()s the
 * segment, which also releases it in the kernel once the client has detached.
 * We hold a mapping ref while cached, so a cached addr always stays valid.
 *
 * Only do_read/do_write use this: do_read_block's client still allocates an
 * ephemeral IPC_PRIVATE segment per call (new id each time), so caching there
 * would never hit and would just pin dead segments.
 *
 * Slots are few and cold entries are dropped: every cached slot pins a whole
 * client bounce segment in the kernel, so a wide cache with no idle release
 * turned an idle board's shm into hundreds of MB of empty transfer buffers.
 */
#define SHM_CACHE_NUM 4
/* an entry untouched for this many requests is cold: detach it so a dead
   client's segment can die instead of being pinned by a warm-looking cache */
#define SHM_CACHE_COLD 64
typedef struct {
    int32_t  shm_id;
    void*    addr;
    uint32_t lru;   /* higher = more recently used */
    int32_t  pins;  /* concurrent users; pinned entries are never evicted */
} shm_cache_t;
static shm_cache_t _shm_cache[SHM_CACHE_NUM];
static uint32_t _shm_cache_tick = 0;

static void* shm_cache_get(int32_t shm_id) {
    if(shm_id <= 0)
        return NULL;

    pthread_mutex_lock(&_shm_lock);
    for(int i=0; i<SHM_CACHE_NUM; i++) {
        if(_shm_cache[i].addr != NULL && _shm_cache[i].shm_id == shm_id) {
            _shm_cache[i].lru = ++_shm_cache_tick;
            _shm_cache[i].pins++;
            void* cached = _shm_cache[i].addr;
            pthread_mutex_unlock(&_shm_lock);
            return cached;
        }
    }
    pthread_mutex_unlock(&_shm_lock);

    /* map outside the lock: shmat is a kernel round-trip */
    void* addr = shmat(shm_id, 0, 0);
    if(addr == (void*)-1 || addr == NULL)
        return NULL;

    pthread_mutex_lock(&_shm_lock);
    /* drop cold unpinned entries first: a cached mapping holds a kernel ref
       on the client's segment, so dead clients' buffers die only once the
       cache lets go (request-count aged, no clock syscall on the IO path) */
    for(int i=0; i<SHM_CACHE_NUM; i++) {
        if(_shm_cache[i].addr != NULL && _shm_cache[i].pins == 0 &&
                (_shm_cache_tick - _shm_cache[i].lru) > SHM_CACHE_COLD) {
            void* cold = _shm_cache[i].addr;
            _shm_cache[i].addr = NULL;
            _shm_cache[i].shm_id = -1;
            pthread_mutex_unlock(&_shm_lock);
            shmdt(cold);
            pthread_mutex_lock(&_shm_lock);
        }
    }
    int free_i = -1, lru_i = -1;
    uint32_t lru_min = 0xffffffff;
    for(int i=0; i<SHM_CACHE_NUM; i++) {
        if(_shm_cache[i].addr != NULL && _shm_cache[i].shm_id == shm_id) {
            /* another worker cached the same segment while we were mapping */
            _shm_cache[i].lru = ++_shm_cache_tick;
            _shm_cache[i].pins++;
            void* cached = _shm_cache[i].addr;
            pthread_mutex_unlock(&_shm_lock);
            shmdt(addr);
            return cached;
        }
        if(_shm_cache[i].addr == NULL) {
            if(free_i < 0)
                free_i = i;
        }
        else if(_shm_cache[i].pins == 0 && _shm_cache[i].lru < lru_min) {
            lru_min = _shm_cache[i].lru;
            lru_i = i;
        }
    }

    int slot = (free_i >= 0) ? free_i : lru_i;
    if(slot < 0) {
        /* every slot pinned by an in-flight request: hand out a one-shot
         * mapping; shm_cache_put() detaches it */
        pthread_mutex_unlock(&_shm_lock);
        return addr;
    }
    void* evict = _shm_cache[slot].addr;
    _shm_cache[slot].shm_id = shm_id;
    _shm_cache[slot].addr = addr;
    _shm_cache[slot].lru = ++_shm_cache_tick;
    _shm_cache[slot].pins = 1;
    pthread_mutex_unlock(&_shm_lock);
    if(evict != NULL)
        shmdt(evict); /* evict unpinned LRU */
    return addr;
}

/* release a mapping obtained via shm_cache_get() */
static void shm_cache_put(int32_t shm_id, void* addr) {
    if(shm_id <= 0 || addr == NULL || addr == (void*)-1)
        return;
    pthread_mutex_lock(&_shm_lock);
    for(int i=0; i<SHM_CACHE_NUM; i++) {
        if(_shm_cache[i].addr == addr && _shm_cache[i].shm_id == shm_id) {
            if(_shm_cache[i].pins > 0)
                _shm_cache[i].pins--;
            pthread_mutex_unlock(&_shm_lock);
            return;
        }
    }
    pthread_mutex_unlock(&_shm_lock);
    shmdt(addr); /* one-shot mapping that never entered the cache */
}

static void do_read(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int size;
    off_t offset;
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    size = proto_read_int(in);
    offset = proto_read_int64(in);
    int32_t shm_id = proto_read_int(in);
    fsinfo_t seed_info, finfo;
    char buffer[READ_BUF_SIZE];
    int32_t rd = -1;

    proto_read_to(in, &seed_info, sizeof(fsinfo_t));
    /* appended after fsinfo so older clients/servers stay compatible */
    uint64_t bphys = 0;
    if(in->size > in->offset)
        bphys = (uint64_t)proto_read_int64(in);
    if(dev_fetch_file_seeded(fd, from_pid, node, &seed_info, &finfo) != 0) {
        PF->addi(out, -1);
        return;
    }
    /*if(vfs_check_access(from_pid, info, R_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    */

    if(dev != NULL && dev->read != NULL) {
        void* buf;
        if(bphys != 0) {
            /* the device fills the caller's own DMA buffer; this process
             * never dereferences buf, it only needs to be non-NULL */
            static char zc_dummy;
            buf = &zc_dummy;
        }
        else if(shm_id == -1) {
            if(size > READ_BUF_SIZE)
                buf = malloc(size);
            else
                buf = buffer;
        }
        else {
            buf = shm_cache_get(shm_id);
        }

        if(buf == (void*)-1 || buf == NULL) {
            PF->addi(out, -1);
        }
        else {
            if(bphys != 0 && dev->read_phys != NULL)
                rd = dev->read_phys(dev, fd, from_pid, &finfo, buf, bphys,
                        size, offset, p);
            else
                rd = dev->read(dev, fd, from_pid, &finfo, buf, size, offset, p);
            PF->addi(out, rd);
            if(rd > 0) {
                if(rd > size)
                    rd = size;
                if(shm_id == -1 && bphys == 0) {
                    PF->add(out, buf, rd);
                }
            }
            else if(rd < 0) {
                PF->addi(out, errno);
            }

            /* cached shm stays mapped; only free the malloc fallback */
            if(shm_id == -1 && bphys == 0 && buf != buffer)
                free(buf);
        }
        if(shm_id != -1)
            shm_cache_put(shm_id, buf);
    }
    else {
        PF->addi(out, -1);
    }

    (void)rd;
    /*
     * Readers like netd/task_read() now clear stale RD before arming a fresh
     * async receive. Clearing RD again here after a RETRY reintroduces the same
     * race we fixed on the write side: a new readable edge can arrive between
     * check_poll_events() and this userspace-side clear, so the blocked reader
     * goes to sleep after the only wakeup for the newly arrived byte stream was
     * just erased.
     */
}

static void do_write(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int32_t size;
    off_t offset;
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    offset = proto_read_int64(in);
    int32_t shm_id = proto_read_int(in);
    fsinfo_t seed_info, finfo;
    int32_t wr = -1;
    
    proto_read_to(in, &seed_info, sizeof(fsinfo_t));
    if(dev_fetch_file_seeded(fd, from_pid, node, &seed_info, &finfo) != 0) {
        PF->addi(out, -1);
        return;
    }
    /*if(vfs_check_access(from_pid, info, W_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    */
    
    if(dev != NULL && shm_id == -2 && dev->write_phys != NULL) {
        /* zero-copy: the device reads the caller's DMA buffer directly */
        size = proto_read_int(in);
        uint64_t bphys = (uint64_t)proto_read_int64(in);
        int wr2 = dev->write_phys(dev, fd, from_pid, &finfo, NULL,
                bphys, size, offset, p);
        finfo.state |= FS_STATE_CHANGED;
        dev_update_file(fd, from_pid, &finfo);
        PF->addi(out, wr2);
        PF->add(out, &finfo, sizeof(fsinfo_t));
        if(wr2 < 0)
            PF->addi(out, errno);
    }
    else if(dev != NULL && dev->write != NULL) {
        void* data;
        if(shm_id == -1)
            data = proto_read(in, &size);
        else {
            size = proto_read_int(in);
            data = shm_cache_get(shm_id);
        }

        if(data == (void*)-1 || data == NULL) {
            PF->addi(out, -1);
        }
        else {
            int wr_size = -1;
            ewokos_addr_t shm_phys = 0;
#if defined(__x86_64__) || defined(__i386__)
            if(shm_id > 0 && dev->write_phys != NULL &&
                    size >= SHM_DMA_WRITE_MIN)
                shm_phys = shm_phy_addr(shm_id, (ewokos_addr_t)data);
#endif
            if(shm_phys != 0) {
                wr_size = dev->write_phys(dev, fd, from_pid, &finfo, data,
                        (uint64_t)shm_phys, size, offset, p);
                if(wr_size < 0)
                    wr_size = dev->write(dev, fd, from_pid, &finfo, data,
                            size, offset, p);
            }
            else {
                wr_size = dev->write(dev, fd, from_pid, &finfo, data, size,
                        offset, p);
            }
            size = wr_size;
            wr = size;
            finfo.state |= FS_STATE_CHANGED;
            dev_update_file(fd, from_pid, &finfo);
            PF->addi(out, size);
            PF->add(out, &finfo, sizeof(fsinfo_t));
            if(size < 0) {
                PF->addi(out, errno);
            }
        }
        /* cached shm stays mapped; proto_read path owns no buffer to free */
        if(shm_id != -1)
            shm_cache_put(shm_id, data);
    }
    else {
        PF->addi(out, -1);
    }

    (void)wr;
    /*
     * Writers like netd clear stale WR edges when arming a new async send.
     * Clearing again here after the device write returns RETRY races against a
     * fast completion: the worker can finish and publish a fresh WR wakeup
     * between check_poll_events() and this userspace-side clear, losing the
     * only edge the blocked writer was waiting for.
     */
}

static void do_read_block(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int size, index;
    size = proto_read_int(in);
    index = proto_read_int(in);
    int32_t shm_id = proto_read_int(in);

    if(dev != NULL && dev->read_block != NULL) {
        void* buf;
        if(shm_id == -1)
            buf = malloc(size);
        else
            buf = shmat(shm_id, 0, 0);
        if(buf == (void*)-1 || buf == NULL) {
            PF->addi(out, -1);
        }
        else {
            size = dev->read_block(dev, from_pid, buf, size, index, p);
            PF->addi(out, size);
            if(size > 0) {
                if(shm_id == -1) {
                    PF->add(out, buf, size);
                }
            }

            if(shm_id != -1 && buf != NULL)
                shmdt(buf);
            else
                free(buf);
        }
    }
    else {
        PF->addi(out, -1);
    }
}

static void do_write_block(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int32_t size, index;
    void* data = proto_read(in, &size);
    index = proto_read_int(in);

    if(dev != NULL && dev->write_block != NULL) {
        size = dev->write_block(dev, from_pid, data, size, index, p);
        PF->addi(out, size);
    }
    else {
        PF->addi(out, -1);
    }
}

static void do_shm(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);

    int shm_id = -1;	
    int size = 0;
    if(dev != NULL && dev->shm != NULL) {
        fsinfo_t finfo;
        if(dev_fetch_file(fd, from_pid, node, &finfo) == 0)
            shm_id = dev->shm(dev, fd, from_pid, &finfo, &size, p);
    }
    PF->addi(out, shm_id)->addi(out, size);
}

static void do_fcntl(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    int32_t cmd = proto_read_int(in);
    fsinfo_t seed_info, finfo;

    proto_read_to(in, &seed_info, sizeof(fsinfo_t));
    if(dev_fetch_file_seeded(fd, from_pid, node, &seed_info, &finfo) != 0) {
        PF->addi(out, -1);
        return;
    }

    proto_t arg_in, arg_out;
    PF->init(&arg_out);

    int32_t arg_size;
    void* arg_data = proto_read(in, &arg_size);
    PF->init_data(&arg_in, arg_data, arg_size);

    int res = -1;
    if(dev != NULL && dev->fcntl != NULL) {
        res = dev->fcntl(dev, fd, from_pid, &finfo, cmd, &arg_in, &arg_out, p);
        if(res == 0)
            dev_update_file(fd, from_pid, &finfo);
    }
    PF->clear(&arg_in);

    PF->addi(out, res)->
            add(out, &finfo, sizeof(fsinfo_t))->
            add(out, arg_out.data, arg_out.size);
    PF->clear(&arg_out);
}

static void do_flush(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)from_pid;
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t finfo;

    if(dev_fetch_file(fd, from_pid, node, &finfo) != 0) {
        PF->addi(out, -1)->addi(out, ENOENT);
        return;
    }
    /*if(vfs_check_access(from_pid, info, W_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    */

    int ret = 0;
    if(dev != NULL && dev->flush != NULL) {
        ret = dev->flush(dev, fd, from_pid, &finfo, p);
    }
    PF->addi(out, ret);
}

static void do_create(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)from_pid;
    ewokos_addr_t node_to = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t info_to, info;

    if(vfs_get_by_node(node_to, &info_to) != 0) {
        PF->addi(out, -1)->addi(out, ENOENT);
        return;
    }

    if(vfs_get_by_node(node, &info) != 0) {
        PF->addi(out, -1)->addi(out, ENOENT);
        return;
    }

    if(vfs_check_access(from_pid, &info_to, W_OK) != 0) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }

    int res = 0;
    if(dev != NULL && dev->create != NULL)
        res = dev->create(dev, from_pid, &info_to, &info, p);

    if(res == 0) {
        PF->addi(out, res)->add(out, &info, sizeof(fsinfo_t));
        return;
    }		
    PF->addi(out, -1);
}

static void do_unlink(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)from_pid;
    ewokos_addr_t node = proto_read_int(in);
    const char* fname = proto_read_str(in);

    fsinfo_t info;
    if(vfs_get_by_node(node, &info) != 0) {
        PF->addi(out, -1)->addi(out, ENOENT);
        return;
    }
    
    /* unlink/rmdir permission is controlled by the containing directory,
     * not by the mode of the entry being removed (Git objects are 0444).
     * uid 0 bypasses the directory gate (POSIX can_write_any_file): this
     * also keeps root able to unlink when the parent walk is unavailable
     * for a mounted filesystem's nodes. */
    fsinfo_t dir_info;
    int have_dir = (vfs_get_parent_by_node(info.node, &dir_info) == 0);
    procinfo_t caller;
    int is_root = (proc_info(from_pid, &caller) == 0 && caller.uid <= 0);
    if(!is_root &&
            (!have_dir ||
            vfs_check_access(from_pid, &dir_info, W_OK) != 0 ||
            vfs_check_access(from_pid, &dir_info, X_OK) != 0)) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    if(have_dir && (dir_info.stat.mode & S_ISVTX) != 0) {
        procinfo_t procinfo;
        if(proc_info(from_pid, &procinfo) != 0 ||
                (procinfo.uid > 0 && procinfo.uid != dir_info.stat.uid &&
                 procinfo.uid != info.stat.uid)) {
            PF->addi(out, -1)->addi(out, EPERM);
            return;
        }
    }

    int res = 0;
    if(dev != NULL && dev->unlink != NULL)
        res = dev->unlink(dev, &info, fname, p);
    else if(!FS_IS_TYPE(info.type, FS_TYPE_FILE) &&
            !FS_IS_TYPE(info.type, FS_TYPE_DIR)) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }
    else
        res = vfs_del_node(info.node);
    PF->addi(out, res);
}

static void do_set(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    fsinfo_t info_old, info;
    proto_read_to(in, &info, sizeof(fsinfo_t));
    int update_kind = proto_read_int(in);
    if(vfs_get_by_node(info.node, &info_old) != 0) {
        PF->addi(out, -1)->addi(out, ENOENT);
        return;
    }

    bool allowed = false;
    if(update_kind == VFS_UPDATE_DATA) {
        allowed = vfs_check_owner(from_pid, &info_old) == 0 ||
                vfs_check_access(from_pid, &info_old, W_OK) == 0;
        info.stat.uid = info_old.stat.uid;
        info.stat.gid = info_old.stat.gid;
        info.stat.mode = info_old.stat.mode;
    }
    else if(update_kind == VFS_UPDATE_METADATA) {
        bool ownership_changed = info.stat.uid != info_old.stat.uid ||
                info.stat.gid != info_old.stat.gid;
        if(ownership_changed) {
            procinfo_t procinfo;
            allowed = proc_info(from_pid, &procinfo) == 0 && procinfo.uid <= 1;
        }
        else {
            allowed = vfs_check_owner(from_pid, &info_old) == 0;
        }
    }

    if(!allowed) {
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }

    int res = 0;
    if(dev != NULL && dev->set != NULL)
        res = dev->set(dev, from_pid, &info, p);
    PF->addi(out, res);
}

static void do_get(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    fsinfo_t info;
    const char* fname = proto_read_str(in);

    int res = -1;
    if(dev != NULL && dev->get != NULL)
        res = dev->get(dev, from_pid, fname, &info, p);
    if(res == 0)
        PF->addi(out, res)->add(out, &info, sizeof(fsinfo_t));
    else
        PF->addi(out, res);
}

static void do_kids(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)from_pid;
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t info;
    proto_read_to(in, &info, sizeof(fsinfo_t));

    if(vfs_check_access(from_pid, &info, R_OK) != 0) {
        slog("error dev_kids: %d\n", info.node);
        PF->addi(out, -1)->addi(out, EPERM);
        return;
    }

    /*
     * Driver contract (see vdevice.h): NULL means the listing FAILED
     * (media read error, bad inode...); an empty directory returns a
     * non-NULL buffer with num == 0.  vfsd caches a successful reply as
     * the directory's final kid list, so a failure must be reported as
     * such (-1) and never as an empty directory, or one transient read
     * error would leave the directory permanently empty until reboot.
     * The array is heap memory owned by this dispatcher: free it after
     * serializing, every FS_CMD_KIDS leaked it before.
     * A driver without a kids callback (ramfsd...) mirrors its whole tree
     * into vfsd at mount time: that tree is authoritative, reply "empty".
     */
    if(dev == NULL || dev->kids == NULL) {
        PF->clear(out)->addi(out, 0);
        return;
    }
    fsinfo_t* kids = NULL;
    uint32_t num = 0;
    kids = dev->kids(dev, &info, &num, p);
    if(kids == NULL) {
        PF->addi(out, -1)->addi(out, EIO);
        return;
    }
    PF->clear(out)->addi(out, num);
    if(num > 0)
        PF->add(out, kids, sizeof(fsinfo_t)*num);
    free(kids);
}

static void do_stat(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    fsinfo_t info;
    proto_read_to(in, &info, sizeof(fsinfo_t));

    node_stat_t stat;

    if(dev != NULL && dev->stat != NULL) {
        int ret = dev->stat(dev, from_pid, &info, &stat, p);
        PF->addi(out, ret);
        PF->add(out, &stat, sizeof(node_stat_t));
    }else{
        PF->addi(out, -1);
    }
}

static char* read_cmd_arg(char* cmd, int* offset) {
    char* p = NULL;
    uint8_t quotes = 0;

    while(cmd[*offset] != 0) {
        char c = cmd[*offset];
        (*offset)++;
        if(quotes) { //read whole quotes content.
            if(c == '"') {
                cmd[*offset-1] = 0;
                return p;
            }
            continue;
        }
        if(c == ' ') { //read next arg.
            if(p == NULL) //skip begin spaces.
                continue;
            cmd[*offset-1] = 0;
            break;
        }
        else if(p == NULL) {
            if(c == '"') { //if start of quotes.
                quotes = 1;
                (*offset)++;
            }
            p = cmd + *offset - 1;
        }
    }
    return p;
}

#define ARG_MAX 16

static char* gen_str(const char* s) {
    char* res;
    if(s == NULL)
        return NULL;
    res = (char*)malloc(strlen(s)+1);
    if(res == NULL)
        return NULL;
    strcpy(res, s);
    return res;
}

static char* do_basic_cmd(vdevice_t* dev, int argc, char** argv) {
    if(strcmp(argv[0], "dev.echo") == 0) {
        if(argc > 1)
            return gen_str(argv[1]);
        else
            return gen_str("");
    }
    return NULL;
}

static void do_cmd(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    const char* cmd = proto_read_str(in);
    if(cmd == NULL || cmd[0] == 0)
        return;

    char* argv[ARG_MAX] = {0};
    int argc = 0;
    int offset = 0;

    while(argc < ARG_MAX) {
        char* arg = read_cmd_arg((char*)cmd, &offset); 
        if(arg == NULL || arg[0] == 0)
            break;
        argv[argc] = (char*)malloc(strlen(arg)+1);
        if(argv[argc] == NULL)
            break;
        strcpy(argv[argc], arg);
        argc++;
    }

    if(argc == 0)
        return;

    char* res = do_basic_cmd(dev, argc, argv);
    if(res == NULL && dev != NULL && dev->cmd != NULL)
        res = dev->cmd(dev, from_pid, argc, argv, p);

    argc = 0;
    while(argc < ARG_MAX) {
        if(argv[argc] != NULL)
            free(argv[argc]);
        argc++;
    }

    if(res != NULL) {
        PF->adds(out, res);
        free(res);
    }
}

static void do_clear_buffer(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    (void)from_pid;
    ewokos_addr_t node = proto_read_int(in);

    int res = -1;
    if(dev != NULL && dev->clear_buffer != NULL)
        res = dev->clear_buffer(dev, node, p);
    PF->addi(out, res);
}

static void do_dev_cntl(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    PF->addi(out, -1);
    if(dev == NULL)
        return;

    int cmd = proto_read_int(in);

    /*
     * DEV_CMD_UMOUNT is a framework-level command handled here for every
     * mounted daemon, whether or not the driver also implements dev_cntl --
     * drivers must NOT special-case it. The driver finalizes the unmount
     * through its dev->umount hook when it provides one (flush caches etc.);
     * otherwise the mount is detached directly. Then release the mount and
     * stop the service so device_run()'s teardown unwinds cleanly. dev->umount
     * is cleared so the teardown does not run the finalize hook a second time.
     */
    if(cmd == DEV_CMD_UMOUNT) {
        if(dev->umount != NULL) {
            dev->umount(dev, dev->mnt_info.node, dev->extra_data);
            dev->umount = NULL;
        }
        vfs_umount(dev->mnt_info.node);
        device_stop(dev);
        PF->clear(out)->addi(out, 0);
        return;
    }

    if(cmd == DEV_CMD_REMOUNT) {
        int32_t sz;
        void* data = proto_read(in, &sz);
        int res = -1;
        /* dev_cntl_by_pid wraps the caller's proto in one outer factor.
         * Decode that inner factor before treating it as the mount path;
         * using data directly makes the leading factor length look like a
         * truncated/empty string (the remount then lands nowhere). */
        proto_t in_arg;
        PF->init(&in_arg);
        if(data != NULL && sz > 0)
            PF->copy(&in_arg, data, sz);
        const char* mnt_point = proto_read_str(&in_arg);
        if(mnt_point != NULL && mnt_point[0] != 0) {
            /* Preserve the filesystem kind and permissions of the original
             * mount.  Remount is also used when the boot filesystem moves
             * from the temporary root to /boot; forcing a character node
             * would leave the filesystem inaccessible after the root switch.
             */
            int type = FS_BASE_TYPE(dev->mnt_info.type);
            int mode = dev->mnt_info.stat.mode;
            if(type == 0)
                type = FS_TYPE_CHAR;
            if(mode == 0)
                mode = 0444;
            res = do_remount(dev, mnt_point, type, mode);
        }
        PF->clear(&in_arg);
        PF->clear(out)->addi(out, res);
        return;
    }

    /* every other command is driver-specific; nothing to do without a handler */
    if(dev->dev_cntl == NULL)
        return;

    int32_t  sz;
    void* data = proto_read(in, &sz);
    
    proto_t in_arg, ret;
    PF->init(&in_arg);
    PF->init(&ret);
    if(data != NULL && sz > 0) 
        PF->copy(&in_arg, data, sz);

    int32_t res = dev->dev_cntl(dev, from_pid, cmd, &in_arg, &ret, p);
    if(res == 0) {
        PF->clear(out)->addi(out, 0)->add(out, ret.data, ret.size);
    }
    else if(res < 0) {
        /*
         * Report the handler's own failure code rather than a flat -1, so a
         * driver can tell the caller which stage of the operation failed.
         * No reply payload is attached: the caller only reads one on success.
         */
        PF->clear(out)->addi(out, res);
    }
    PF->clear(&in_arg);
    PF->clear(&ret);
}

static void do_poll(vdevice_t* dev, int from_pid, proto_t *in, proto_t* out, void* p) {
    int fd = proto_read_int(in);
    ewokos_addr_t node = proto_read_int(in);
    fsinfo_t seed_info, finfo;

    PF->addi(out, -1);
    proto_read_to(in, &seed_info, sizeof(fsinfo_t));
    if(dev_fetch_file_seeded(fd, from_pid, node, &seed_info, &finfo) != 0 ||
            dev == NULL || dev->check_poll_events == NULL) {
        return;
    }

    uint32_t events = dev->check_poll_events(dev, fd, from_pid, &finfo, p);
    PF->clear(out)->addi(out, 0)->addi(out, events);
}

static void do_interrupt(vdevice_t* dev, proto_t *in, void* p) {
    if(dev != NULL && dev->interrupt != NULL) {
        dev->interrupt(dev, in, p);
    }
}

/* Opt-in serialization for drivers whose former single worker protected
 * mutable state. A loop step takes the same lock only around state access. */
static pthread_mutex_t serial_lock = PTHREAD_MUTEX_INITIALIZER;
static bool serial;
void device_route_serial(void) { serial = true; }
void device_route_lock(void) { if(serial) pthread_mutex_lock(&serial_lock); }
void device_route_unlock(void) { if(serial) pthread_mutex_unlock(&serial_lock); }

static void handle(int from_pid, int cmd, proto_t* in, proto_t* out, void* p) {
    vdevice_t* dev = (vdevice_t*)p;
    if(dev == NULL)
        return;
    PF->clear(out);

    p = dev->extra_data;
    device_route_lock();
    switch(cmd) {
    case FS_CMD_OPEN:
        do_open(dev, from_pid, in, out, p);
        break;
    case FS_CMD_STAT:
        do_stat(dev, from_pid, in, out, p);
        break;
    case FS_CMD_CLOSE:
        do_close(dev, from_pid, in, out, p);
        break;
    case FS_CMD_DUP:
        do_dup(dev, from_pid, in, out, p);
        break;
    case FS_CMD_READ:
        do_read(dev, from_pid, in, out, p);
        break;
    case FS_CMD_WRITE:
        do_write(dev, from_pid, in, out, p);
        break;
    case FS_CMD_READ_BLOCK:
        do_read_block(dev, from_pid, in, out, p);
        break;
    case FS_CMD_WRITE_BLOCK:
        do_write_block(dev, from_pid, in, out, p);
        break;
    case FS_CMD_SHM:
        do_shm(dev, from_pid, in, out, p);
        break;
    case FS_CMD_FLUSH:
        do_flush(dev, from_pid, in, out, p);
        break;
    case FS_CMD_CNTL:
        do_fcntl(dev, from_pid, in, out, p);
        break;
    case FS_CMD_CREATE:
        do_create(dev, from_pid, in, out, p);
        break;
    case FS_CMD_UNLINK:
        do_unlink(dev, from_pid, in, out, p);
        break;
    case FS_CMD_SET:
        do_set(dev, from_pid, in, out, p);
        break;
    case FS_CMD_GET:
        do_get(dev, from_pid, in, out, p);
        break;
    case FS_CMD_KIDS:
        do_kids(dev, from_pid, in, out, p);
        break;
    case FS_CMD_CMD:
        do_cmd(dev, from_pid, in, out, p);
        break;
    case FS_CMD_POLL:
        do_poll(dev, from_pid, in, out, p);
        break;
    case FS_CMD_CLEAR_BUFFER:
        do_clear_buffer(dev, from_pid, in, out, p);
        break;
    case FS_CMD_INTERRUPT:
        do_interrupt(dev, in, p);
        break;
    case FS_CMD_DEV_CNTL:
        do_dev_cntl(dev, from_pid, in, out, p);
        break;
    }
    device_route_unlock();
}

static int do_mount(vdevice_t* dev, int type, int mode) {
    fsinfo_t info;
    memset(&info, 0, sizeof(fsinfo_t));

    //create a non-father node 
    strcpy(info.name, dev->mnt_info.name);
    info.type = type;
    if(FS_IS_TYPE(type, FS_TYPE_DIR))
        info.stat.size = 1024;
    info.stat.uid = getuid();
    info.stat.gid = getgid();
    info.stat.mode = mode;
    vfs_new_node(&info, 0, true, false); // 0 means no father node

    if(dev->mount != NULL) { //do device mount precess
        if(dev->mount(dev, &info, dev->extra_data) != 0) {
            vfs_del_node(info.node);
            return -1;
        }
    }

    //mount the new node to mnt_point, previous node will be saved as well
    if(vfs_mount(dev->mnt_info.node, info.node, dev->desc) != 0) {
        vfs_del_node(info.node);
        return -1;
    }
    memcpy(&dev->mnt_info, &info, sizeof(fsinfo_t));
    return 0;
}

/* Move a live device mount into the current namespace.  Install the new
 * mount before detaching the old one so a failed remount leaves the daemon
 * usable at its existing path. */
static int do_remount(vdevice_t* dev, const char* mnt_point, int type, int mode) {
    if(dev == NULL || mnt_point == NULL || mnt_point[0] == 0)
        return -1;

    fsinfo_t old_info = dev->mnt_info;
    fsinfo_t target;
    memset(&target, 0, sizeof(target));
    if(vfs_get_by_name(mnt_point, &target) != 0) {
        if(vfs_create(mnt_point, &target, FS_BASE_TYPE(type), mode, true, true) != 0) {
            slog("vdevice: remount create failed path=%s\n", mnt_point);
            return -1;
        }
    }
    dev->mnt_info = target;
    if(do_mount(dev, type, mode) != 0) {
        slog("vdevice: remount mount failed path=%s\n", mnt_point);
        dev->mnt_info = old_info;
        return -1;
    }
    dev->prev_mnt_node = old_info.node;

    slog("vdevice: remount mounted path=%s node=%u old=%u\n", mnt_point,
            (unsigned)dev->mnt_info.node, (unsigned)old_info.node);

    /* The old mount belongs to the boot RAMFS, which is already covered by
     * the selected rootfs.  Leave that detached mount in the daemon's mount
     * set until process teardown; vfsd_umount_by_pid() will reclaim it with
     * the new mount and avoids tearing down a node that may still be part of
     * the old namespace during the root switch. */
    return 0;
}

void vdevice_wakeup(vdevice_t* dev, int event) {
    if(dev == NULL)
        return;
    vfs_wakeup(dev->mnt_info.node, event);
    if(dev->prev_mnt_node != 0 && dev->prev_mnt_node != dev->mnt_info.node)
        vfs_wakeup(dev->prev_mnt_node, event);
}

static void sig_stop(int sig_no, void* p) {
  (void)sig_no;
  vdevice_t* dev = (vdevice_t*)p;
  dev->terminated = true;
}

static void device_handled(void* p) {
    vdevice_t* dev = (vdevice_t*)p;
    if (dev != NULL && dev->handled != NULL) {
        dev->handled(dev, dev->extra_data);
    }
}

static void* device_loop_thread_entry(void* arg) {
        vdevice_t* dev = (vdevice_t*)arg;

        if(dev == NULL)
                return NULL;

        while(!dev->terminated) {
                if(dev->loop_step != NULL)
                        dev->loop_step(dev, dev->extra_data);
                else
                        usleep(100000);
        }
        return NULL;
}

void device_stop(vdevice_t* dev) {
    if(dev == NULL)
        return;

    dev->terminated = true;
}

/* The only retry after submission is an explicit refusal before dispatch.
 * In particular GET_EVT pops a queue and must never run twice. */
#define QUERY_DECLINED (-4097)
static int route_query(int pid, int cmd, proto_t* out, int* result) {
    ipc_service_t service;
    if(ipc_router_service(pid, pid, &service) || !(service.features & IPC_IO_QUERY))
        return 0;
    ipc_packet_t pkt = {.env.msg.opcode=IPC_IO_QUERY, .length=sizeof(cmd)};
    memcpy(pkt.data, &cmd, sizeof(cmd));
    if(ipc_packet_submit(service.conn, &pkt)) return 0;
    *result = -1;
    if(!ipc_packet_wait(&pkt)) {
        if(pkt.result == QUERY_DECLINED && !pkt.length) return 0;
        if(pkt.result <= 0 && pkt.length <= IPC_INLINE_MAX) {
            *result = pkt.result;
            if(!pkt.result) PF->copy(out, pkt.data, pkt.length);
        }
    }
    ipc_router_record(IPC_ROUTE_INLINE, *result ? -1 : (int)pkt.length, 0);
    return 1;
}

int dev_cntl_by_pid(int pid, int cmd, proto_t* in, proto_t* out) {
    int routed;
    if(!in && out && cmd >= 0 && route_query(pid, cmd, out, &routed)) return routed;
    proto_t in_arg;
    PF->init(&in_arg)->addi(&in_arg, cmd);

    if(in != NULL)
        PF->add(&in_arg, in->data, in->size);

    int res = -1;
    if(out != NULL) {
        proto_t ret;
        PF->init(&ret);
        res = ipc_call(pid, FS_CMD_DEV_CNTL, &in_arg, &ret);
        PF->clear(&in_arg);
        if(res != 0) {
            PF->clear(&ret);
            return -1;
        }

        res = proto_read_int(&ret);
        /*
         * Negative handler status is passed through unchanged: drivers use
         * distinct negative codes to report which stage of an operation
         * failed, and callers test against zero rather than against -1.
         * Anything positive is not a valid status, so it is normalised.
         */
        if(res > 0)
            res = -1;
        if(res == 0) {
            int32_t sz;
            void *data = proto_read(&ret, &sz);
            PF->copy(out, data, sz);
        }
        PF->clear(&ret);
    }
    else {
        res = ipc_call(pid, FS_CMD_DEV_CNTL, &in_arg, NULL);
        PF->clear(&in_arg);
    }
    return res;
}

char* dev_cmd_by_pid(int pid, const char* cmd) {
    proto_t in_arg;
    PF->init(&in_arg)->adds(&in_arg, cmd);

    int res = -1;
    proto_t out;
    PF->init(&out);
    res = ipc_call(pid, FS_CMD_CMD, &in_arg, &out);
    PF->clear(&in_arg);
    if(res != 0) {
        PF->clear(&out);
        return NULL;
    }

    const char* s = proto_read_str(&out);
    char* ret = NULL;
    if(s != NULL) {
        ret = (char*)calloc(1, strlen(s)+1);
        strcpy(ret, s);
    }
    PF->clear(&out);
    return ret;
}

int dev_get_pid(const char* fname) {
    fsinfo_t info;
    if(vfs_get_by_name(fname, &info) != 0)
        return -1;
    return info.mount_pid;
}

int dev_cntl(const char* fname, int cmd, proto_t* in, proto_t* out) {
    int pid = dev_get_pid(fname);
    if(pid < 0)
        return -1;
    return dev_cntl_by_pid(pid, cmd, in, out);
}

char* dev_cmd(const char* fname, const char* cmd) {
    int pid = dev_get_pid(fname);
    if(pid < 0)
        return NULL;
    return dev_cmd_by_pid(pid, cmd);
}

/* Opt in only for drivers whose callbacks are already concurrency-safe.
 * Stay on the same file-cache and permission paths as the RPC dispatcher. */
static uint32_t route_features;
static bool route_adaptive;

void device_route_adaptive(void) {
    route_adaptive = true;
}
static ipc_endpoint_t route_ep;
static const int* queries;
static unsigned query_count;

void device_route_queries(const int* commands, unsigned count) {
    queries = commands;
    query_count = commands ? count : 0;
}

static int query_packet(vdevice_t* dev, ipc_packet_t* pkt, int pid) {
    int cmd;
    if(!dev->dev_cntl || pkt->env.msg.type != IPC_MSG_INLINE || pkt->length != sizeof(cmd))
        return -1;
    memcpy(&cmd, pkt->data, sizeof(cmd));
    pkt->length = 0;
    pkt->result = QUERY_DECLINED;
    for(unsigned i=0; i<query_count; i++) {
        if(queries[i] != cmd || cmd < 0) continue;
        proto_t in, out;
        PF->init(&in);
        PF->init(&out);
        int rc = dev->dev_cntl(dev, pid, cmd, &in, &out, dev->extra_data);
        pkt->result = rc < 0 && rc != QUERY_DECLINED ? rc : -1;
        if(!rc && out.size <= IPC_INLINE_MAX) {
            if(out.size) memcpy(pkt->data, out.data, out.size);
            pkt->length = out.size;
            pkt->result = 0;
        }
        PF->clear(&in);
        PF->clear(&out);
        return 0;
    }
    return 0;
}

void device_enable_router(uint32_t features) {
    route_features = features;
}

static int device_packet(vdevice_t* dev, ipc_packet_t* pkt) {
    ipc_io_header_t h;
    unsigned op = pkt->env.msg.opcode;
    int pid = pkt->env.sender_pid;
    if(!op || (op & (op-1)) || !(route_features & op)) return -1;
    if(op == IPC_IO_QUERY) return query_packet(dev, pkt, pid);
    if(pkt->length < sizeof(h))
        return -1;
    memcpy(&h, pkt->data, sizeof(h));
    pkt->result = -1;
    if(op == IPC_IO_KIDS) {
        if(pkt->env.msg.type != IPC_MSG_INLINE || !dev->kids ||
                file_owner_pid(pid) != get_vfsd_pid() ||
                vfs_check_access(pid, &h.info, R_OK) != 0)
            return -1;
        uint32_t count = 0;
        fsinfo_t* items = dev->kids(dev, &h.info, &count, dev->extra_data);
        if(!items)
            return -1;
        /* Only the read-only directory query may retry on explicit overflow. */
        if(count > IPC_INLINE_MAX / sizeof(*items)) {
            pkt->result = IPC_IO_OVERFLOW;
            pkt->length = 0;
        }
        else {
            pkt->result = count;
            pkt->length = count * sizeof(*items);
            memcpy(pkt->data, items, pkt->length);
        }
        free(items);
        return 0;
    }
    if(!h.size || h.size > IPC_BUFFER_MAX_SIZE)
        return -1;
    void* data;
    int writing = op == IPC_IO_WRITE || op == IPC_IO_BLOCK_WRITE;
    int small = pkt->env.msg.type == IPC_MSG_INLINE;
    if(small) {
        if(!(route_features & IPC_IO_INLINE) || h.size > IPC_IO_INLINE_MAX ||
                (writing && pkt->length < sizeof(h) + h.size))
            return -1;
        data = pkt->data + sizeof(h);
    }
    else {
        ipc_borrow_view_t v;
        if(!(route_features & IPC_IO_BORROW) || ipc_borrow_view(&pkt->env, &v) ||
                v.size != h.size || v.rights != (writing ? IPC_BUFFER_READ : IPC_BUFFER_RW))
            return -1;
        data = v.addr;
    }
    int n;
    if(op == IPC_IO_BLOCK_WRITE && dev->write_block)
        n = dev->write_block(dev, pid, data, h.size, h.offset, dev->extra_data);
    else if(op == IPC_IO_BLOCK && dev->read_block)
        n = dev->read_block(dev, pid, data, h.size, h.offset, dev->extra_data);
    else {
        fsinfo_t info;
        /* h.info.data may be a driver-private pointer (e.g. ramfs).
         * On a cache miss recover metadata from vfsd, never from the packet. */
        if((op != IPC_IO_READ && op != IPC_IO_WRITE) ||
                h.fd < 0 || h.fd >= MAX_OPEN_FILE_PER_PROC ||
                dev_fetch_file(h.fd, pid, h.info.node, &info) != 0 ||
                info.mount_pid != getpid())
            return -1;
        if(op == IPC_IO_READ && dev->read)
            n = dev->read(dev, h.fd, pid, &info, data, h.size, h.offset, dev->extra_data);
        else if(op == IPC_IO_WRITE && dev->write) {
            n = dev->write(dev, h.fd, pid, &info, data, h.size, h.offset, dev->extra_data);
            info.state |= FS_STATE_CHANGED;
            dev_update_file(h.fd, pid, &info);
            h.info = info;
        }
        else
            return -1;
    }
    h.error = n < 0 ? errno : 0;
    memcpy(pkt->data, &h, sizeof(h));
    pkt->length = sizeof(h);
    if(n > (int)h.size)
        return -1;
    if(small && !writing && n > 0)
        pkt->length += n;
    pkt->result = n;
    return 0;
}

static void* device_packet_loop(void* arg) {
    ipc_packet_t pkt;
    /* Only this worker opts into locality hints, never the client or
     * the device's interrupt/legacy service threads. Optional on older
     * kernels: a rejected hint leaves normal queue delivery intact. */
    if(route_adaptive)
        ipc_server_adaptive(route_ep, 1);
    int rc = ipc_packet_receive(route_ep, &pkt);
    for(;;) {
        if(rc == IPC_MSG_CLOSED)
            break;
        if(rc) {
            usleep(1000);
            rc = ipc_packet_receive(route_ep, &pkt);
            continue;
        }
        device_route_lock();
        int failed = device_packet(arg, &pkt);
        device_route_unlock();
        if(failed) {
            pkt.result = -1;
            pkt.length = 0;
        }
        rc = ipc_packet_reply_receive(route_ep, &pkt);
        /* CLOSED may refer to an abandoned ticket. Only a standalone
         * receive can establish that the service endpoint itself died. */
        if(rc == IPC_MSG_CLOSED) {
            /* A closed endpoint may still have a delivered loan to return. */
            if(pkt.env.reply) ipc_packet_reply(&pkt);
            rc = ipc_packet_receive(route_ep, &pkt);
        }
    }
    return NULL;
}

int device_run(vdevice_t* dev, const char* mnt_point, int mnt_type, int mode, bool multi_task) {
    if(dev == NULL)
        return -1;
    device_init(dev);

    sys_signal(SYS_SIG_STOP, sig_stop, dev);

    if(mnt_point != NULL) {
        if(vfs_get_by_name(mnt_point, &dev->mnt_info) != 0) {
            if(vfs_create(mnt_point, &dev->mnt_info, FS_BASE_TYPE(mnt_type), mode, true, true) != 0)
                return -1;
        }

        if(do_mount(dev, mnt_type, mode) != 0)
            return -1;
    }

    int ipc_flags = 0;
    pthread_t loop_tid;
    bool loop_thread_started = false;

    if(dev->loop_step != NULL)
        ipc_flags |= IPC_NON_BLOCK;

    if(multi_task) {
        /*
         * IPC_MULTI_TASK dispatches every request on a concurrent kernel
         * worker task that shares THIS process's heap with the main context
         * and with every other worker. newlib's malloc/free are only safe
         * under that concurrency when __malloc_lock()/__malloc_unlock()
         * actually take the guard, and those are gated on
         * _proc_global_need_lock -- a flag otherwise flipped on solely by
         * thread_create(). A multi-task server that spawns no libc thread of
         * its own (netd leaves loop_step_threaded false and lets the kernel
         * pool run the handlers, so the pthread_create() below never fires)
         * would leave the heap UNPROTECTED: the main context and pool workers
         * malloc/free proto_t and I/O buffers concurrently, corrupting the
         * free list and wedging a worker inside the allocator. The stuck
         * worker never replies, so the client's IPC (e.g. a socket recv)
         * hangs forever even though the driver already holds the data -- the
         * xBrowser stall right after a large HTTP response. Arm the guard
         * while still single-threaded, BEFORE ipc_serv_run() opens the pool.
         */
        proc_malloc_lock_prepare();
        _proc_global_need_lock = true;
        ipc_flags |= IPC_MULTI_TASK;
    }

    /*
     * A refused SYS_IPC_SETUP (the kernel could not give the handler its
     * stack) means ipc_ready() was never announced. Falling into the loop
     * below would leave this process alive but unreachable, and whoever
     * started the driver - ipcserv in init.rd - sits in ipc_wait_ready() on
     * a live pid forever: the boot stops on that line with nothing logged.
     * Say so, undo the mount and return, so the caller exits and the waiter
     * sees the pid go away. No retry here: the refusal is not transient from
     * this process's point of view.
     */
    if(ipc_serv_run(handle, device_handled, dev, ipc_flags) != 0) {
        klog("device_run: ipc setup refused, %s is not served\n",
                mnt_point != NULL ? mnt_point : "(no mount point)");
        if(mnt_point != NULL && dev->umount != NULL)
            dev->umount(dev, dev->mnt_info.node, dev->extra_data);
        vfs_umount(dev->mnt_info.node);
        _files_hash = NULL;
        return -1;
    }

    pthread_t router_tid;
    bool routing = false;
    int res = 0;
    if(dev->mounted != NULL)
        res = dev->mounted(dev, dev->mnt_info.node, dev->extra_data);

    if(res == 0) {
        if(route_features && multi_task && ipc_endpoint_create(16, &route_ep) == 0) {
            if(ipc_advertise(route_ep, route_features) == 0 &&
                    pthread_create(&router_tid, NULL, device_packet_loop, dev) == 0)
                routing = true;
            else
                ipc_endpoint_close(route_ep);
        }
        if(dev->loop_step != NULL && dev->loop_step_threaded) {
            if(pthread_create(&loop_tid, NULL, device_loop_thread_entry, dev) == 0) {
                pthread_detach(loop_tid);
                loop_thread_started = true;
            }
        }

        while(!dev->terminated) {
            if(loop_thread_started) {
                usleep(100000);
            }
            else if(dev->loop_step != NULL) {
                dev->loop_step(dev, dev->extra_data);
            }
            else {
                usleep(100000);
            }
        }
    }

    if(routing) {
        ipc_endpoint_close(route_ep);
        pthread_join(router_tid, NULL);
    }
    /*
     * Stop accepting new IPC requests before tearing down the mount/cache.
     * Otherwise late FS_CMD_CLOSE / POLL traffic can race with userspace
     * cleanup and strand the service in teardown even though the caller app
     * has already decided to exit.
     */
    ipc_disable();
    if(mnt_point != NULL && dev->umount != NULL) {
        dev->umount(dev, dev->mnt_info.node, dev->extra_data);
    }
    vfs_umount(dev->mnt_info.node);
    /*
     * _files_hash is process-global state for this device server. Freeing it
     * here races with delayed close notifications that can still arrive while
     * the process is unwinding. Let process exit reclaim the heap instead.
     */
    _files_hash = NULL;
    return 0;
}

#ifdef __cplusplus
}
#endif
