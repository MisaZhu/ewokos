#include <ewoksys/devcmd.h>
#include <ewoksys/ipc.h>
#include <ewoksys/vfs.h>
#include <ewoksys/dma.h>
#include <ewoksys/sys.h>
#include <sys/shm.h>
#include <sys/errno.h>
#include <unistd.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>

#ifdef __cplusplus
extern "C" {
#endif

int dev_set(int dev_pid, fsinfo_t* info, int update_kind) {
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->add(&in, info, sizeof(fsinfo_t))->addi(&in, update_kind);

    int res = ipc_call(dev_pid, FS_CMD_SET, &in, &out);
    PF->clear(&in);
    if(res != 0) {
        PF->clear(&out);
        return res;
    }

    res = proto_read_int(&out);
    if(res != 0)
        errno = proto_read_int(&out);
    PF->clear(&out);
    return res;
}

/* vfs_get_by_name() calls dev_stat() on every path lookup. An unbounded
 * ipc_call() here parked the caller forever when the mount daemon stopped
 * answering (seen with sdfsd on the raspi5 SD path), taking down every
 * shared service that resolves a path. Keep the wait inside a budget; the
 * caller keeps the vfsd node info when the stat update is skipped. */
#define DEV_STAT_BUDGET_US 2000000U

int dev_stat(int dev_pid,  fsinfo_t* info, node_stat_t* stat) {
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->add(&in, info, sizeof(fsinfo_t));
    int res = ipc_call_bounded(dev_pid, FS_CMD_STAT, &in, &out, DEV_STAT_BUDGET_US);
    PF->clear(&in);
    if(res != 0) {
        PF->clear(&out);
        return res;
    }
    res = proto_read_int(&out);
    if(res == 0)
        proto_read_to(&out, stat, sizeof(node_stat_t));

    PF->clear(&out);
    return res;
}

int dev_get_by_name(int dev_pid, const char* fname, fsinfo_t* info) {
    int res;
    proto_t in, out;
    PF->init(&in)->adds(&in, fname);
    PF->init(&out);
    res = ipc_call(dev_pid, FS_CMD_GET, &in, &out);
    PF->clear(&in);
    if(res == 0) {
        res = proto_read_int(&out); //res = node
        if(res == 0) {
            if(info != NULL){
                proto_read_to(&out, info, sizeof(fsinfo_t));
                //fix me: update stat form device
                //dev_stat(info->mount_pid, info, &info->stat);
            }
        }
        else
            res = -1;
    }
    PF->clear(&out);
    return res;	
}

fsinfo_t* dev_kids(int dev_pid, fsinfo_t* info, uint32_t *num) {
    fsinfo_t* ret = NULL;
    if(info == NULL)
        return NULL;

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->
        addi(&in, info->node)->
        add(&in, info, sizeof(fsinfo_t));
    int res = ipc_call(info->mount_pid, FS_CMD_KIDS, &in, &out);	
    if(res == 0) {
        uint32_t n = proto_read_int(&out);
        *num = n;
        if(n > 0) {
            ret = (fsinfo_t*)malloc(n * sizeof(fsinfo_t));
            proto_read_to(&out, ret, n * sizeof(fsinfo_t));
        }
    }
    PF->clear(&out);
    PF->clear(&in);
    return ret;
}

int dev_unlink(int dev_pid, ewokos_addr_t node, const char* fname) {
    /* The mount daemon resolves fname from its own filesystem root (e.g.
     * ext3_ino_by_fname always starts at the root inode), never from the
     * caller's cwd. The node above was looked up through vfs_get_by_name,
     * which applies vfs_fullname; ship the same absolute path so a relative
     * operand (rm -r from a non-root cwd) cannot miss the entry and fail
     * with a bogus EPERM. */
    char fullname[FS_FULL_NAME_MAX+1] = {0};
    vfs_fullname(fname, fullname, FS_FULL_NAME_MAX);

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, node)->adds(&in, fullname);

    int res = ipc_call(dev_pid, FS_CMD_UNLINK, &in, &out);
    PF->clear(&in);
    if(res != 0) {
        PF->clear(&out);
        return res;
    }

    res = proto_read_int(&out);
    if(res != 0)
        errno = proto_read_int(&out);
    PF->clear(&out);
    return res;
}

int dev_open(int dev_pid, int fd, fsinfo_t* info, int oflag) {
    proto_t in, out;
    PF->init(&out);
    /* Ship the whole fsinfo the vfsd just handed us: the driver then needs no
     * extra VFS_GET_BY_NODE round trip, which also closes the window where an
     * announimous node created by VFS_OPEN is not visible yet/anymore. */
    PF->init(&in)->
        addi(&in, fd)->
        addi(&in, info->node)->
        add(&in, info, sizeof(fsinfo_t))->
        addi(&in, oflag);

    int res = ipc_call(dev_pid, FS_CMD_OPEN, &in, &out);
    PF->clear(&in);
    if(res != 0) {
        PF->clear(&out);
        return res;
    }
    res =	proto_read_int(&out);
    if(res != 0)
        errno = proto_read_int(&out);
    else
        proto_read_to(&out, info, sizeof(fsinfo_t));

    PF->clear(&in);
    PF->clear(&out);
    return res;
}

#define SHM_ON  256
/* Bounce segment cap. 16M (the NVMe throughput commit) pinned a full 16M
   run per fd-direction for the fd's whole life even while idle, and the
   server-side mapping cache pinned them again: an idle board showed ~1G
   of shm that was nothing but empty transfer buffers. 1M keeps the
   bounce path for every non-zero-copy transfer (>=4M DMA reads bypass
   shm entirely) while an idle fd costs 2M instead of 32M. */
#define SHM_MAX (1024*1024)

/*
 * Per-fd persistent transfer buffer cache.
 *
 * Reads and writes need distinct segments: a socket can have one thread
 * receiving while another is sending. The per-direction lock also keeps two
 * same-direction calls from overwriting a segment while its IPC is in flight.
 * Segments are freed on close and their stale pointers dropped after fork.
 */
#define IO_SHM_READ  0
#define IO_SHM_WRITE 1
#define IO_SHM_DIRS  2

typedef struct {
    int32_t  shm_id;
    void*    addr;
    uint32_t size;
    pthread_mutex_t lock;
} io_shm_t;

static io_shm_t _io_shm[MAX_OPEN_FILE_PER_PROC][IO_SHM_DIRS];

/* Caller holds c->lock. */
static void* get_io_shm(io_shm_t* c, int fd, int dir) {
    if(c->addr != NULL)
        return c->addr;

    /*
     * Always allocate the segment at the maximum transfer size. A keyed
     * segment can outlive this fd's close() while a server still holds a
     * mapping, and shmget() returns the existing segment WITHOUT resizing;
     * fixing the size at SHM_MAX makes every (re)use large enough and removes
     * any grow/overflow path.
     *
     * Keyed (non-private) 0666 segment: the fs/device server is an unrelated
     * process and cannot map an IPC_PRIVATE (family-only) segment. Key is
     * unique per (fd, direction, pid) and stable across calls so the
     * server-side mapping cache stays warm.
     */
    /* The size tag keeps segments of different SHM_MAX apart: pids recycle,
     * and shmget() returns an existing keyed segment WITHOUT resizing, so a
     * leftover smaller segment from an older build would otherwise be handed
     * back and the transfer would run off its end. */
    key_t key = ((key_t)(fd * IO_SHM_DIRS + dir + 1) << 16) |
            (getpid() & 0xffff) |
            ((key_t)((SHM_MAX >> 18) & 0xff) << 24);
    int32_t shm_id = shmget(key, SHM_MAX, 0666|IPC_CREAT);
    if(shm_id == -1)
        return NULL;
    void* shm = shmat(shm_id, 0, 0);
    if(shm == (void*)-1) {
        shmctl(shm_id, IPC_RMID, NULL);
        return NULL;
    }

    c->shm_id = shm_id;
    c->addr = shm;
    c->size = SHM_MAX;
    return shm;
}

void dev_io_on_close(int fd) {
    if(fd < 0 || fd >= MAX_OPEN_FILE_PER_PROC)
        return;
    for(int dir=0; dir<IO_SHM_DIRS; dir++) {
        io_shm_t* c = &_io_shm[fd][dir];
        pthread_mutex_lock(&c->lock);
        if(c->addr != NULL)
            shmdt(c->addr);
        c->addr = NULL;
        c->shm_id = -1;
        c->size = 0;
        pthread_mutex_unlock(&c->lock);
    }
}

void dev_io_on_fork(void) {
    /* The child is single-threaded and never mapped these pages. */
    for(uint32_t i=0; i<MAX_OPEN_FILE_PER_PROC; i++) {
        for(int dir=0; dir<IO_SHM_DIRS; dir++) {
            io_shm_t* c = &_io_shm[i][dir];
            c->addr = NULL;
            c->shm_id = -1;
            c->size = 0;
            c->lock = PTHREAD_MUTEX_INITIALIZER;
        }
    }
}

#define DEV_DMA_SYNC_CHUNK (4u * 1024u * 1024u)
static void dev_dma_cache_sync(void* buf, uint32_t size, int op) {
    uint8_t* p = (uint8_t*)buf;
    while(size > 0) {
        uint32_t n = size > DEV_DMA_SYNC_CHUNK ? DEV_DMA_SYNC_CHUNK : size;
        sys_cache_op(p, n, op);
        p += n;
        size -= n;
    }
}

static void* io_copy_half(void* arg) {
    struct { char* d; const char* s; size_t n; }* j = arg;
    memcpy(j->d, j->s, j->n);
    return NULL;
}

static int dev_read_min_zc_inner(int dev_pid, int fd, fsinfo_t* info,
        off_t offset, void* buf, uint32_t size, uint32_t zc_min,
        int allow_zc) {
    int32_t shm_id = -1;
    void* shm = NULL;
    io_shm_t* io = NULL;
    ewokos_addr_t bphys = 0;
    /* SHM_MAX bounds the bounce segment, not the transfer: a zero-copy read
     * into a caller DMA buffer never touches shm, so it may be larger. */
    int zc = (allow_zc && size >= zc_min && offset >= 0 &&
            ((offset & 4095) == 0) && ((size & 4095) == 0) &&
            dma_range_cached((ewokos_addr_t)buf, size, &bphys));
    if(!zc && size > SHM_MAX)
        size = SHM_MAX;
    /* zc: the device fills this caller DMA buffer directly. Invalidate any
     * dirty/stale CPU lines around the device write so cached DMA buffers
     * stay correct on non-coherent platforms too. */
    if(zc)
        dev_dma_cache_sync(buf, size, SYS_CACHE_OP_CLEAN_INVAL);
    if(!zc && size > SHM_ON && fd >= 0 && fd < MAX_OPEN_FILE_PER_PROC) {
        io = &_io_shm[fd][IO_SHM_READ];
        pthread_mutex_lock(&io->lock);
        shm = get_io_shm(io, fd, IO_SHM_READ);
        if(shm != NULL)
            shm_id = io->shm_id;
        else {
            pthread_mutex_unlock(&io->lock);
            io = NULL;
        }
    }

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->
        addi(&in, fd)->
        addi(&in, info->node)->
        addi(&in, size)->
        addi64(&in, offset)->
        addi(&in, shm_id)->
        add(&in, info, sizeof(fsinfo_t));
    PF->addi64(&in, bphys);

    int res = -1;
    int retry_buffered = 0;
    if(ipc_call(dev_pid, FS_CMD_READ, &in, &out) == 0) {
        int rd = proto_read_int(&out);
        res = rd;
        if(rd > 0) {
            if(bphys != 0) {
                /* already in the caller's buffer; drop stale cache lines */
                uint32_t inv = rd < (int)size ? (uint32_t)rd : size;
                dev_dma_cache_sync(buf, inv, SYS_CACHE_OP_INVAL);
            }
            else if(shm_id != -1 && shm != NULL) {
                /* A single core copies at ~4 GB/s; two halve the time on a
                 * large transfer, which is the last non-overlapped cost in
                 * the read path.  Only worth the thread churn when big. */
                if(rd >= 4194304) {
                    size_t half = (size_t)rd / 2;
                    half &= ~(size_t)63;
                    struct { char* d; const char* s; size_t n; } job = {
                        (char*)buf + half, (const char*)shm + half,
                        (size_t)rd - half };
                    pthread_t t;
                    if(pthread_create(&t, NULL, io_copy_half, &job) == 0) {
                        memcpy(buf, shm, half);
                        pthread_join(t, NULL);
                    } else {
                        memcpy(buf, shm, rd);
                    }
                } else {
                    memcpy(buf, shm, rd);
                }
            }
            else
                proto_read_to(&out, buf, rd);
        }
        else if(rd < 0 && out.size > out.offset) {
            int e = proto_read_int(&out);
            if(zc && e == EINVAL)
                retry_buffered = 1;
            else
                errno = e;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    if(io != NULL)
        pthread_mutex_unlock(&io->lock);
    if(retry_buffered)
        return dev_read_min_zc_inner(dev_pid, fd, info, offset, buf, size,
                zc_min, 0);
    return res;
}

static int dev_read_min_zc(int dev_pid, int fd, fsinfo_t* info, off_t offset,
        void* buf, uint32_t size, uint32_t zc_min) {
    return dev_read_min_zc_inner(dev_pid, fd, info, offset, buf, size,
            zc_min, 1);
}

int dev_read(int dev_pid, int fd, fsinfo_t* info, off_t offset, void* buf, uint32_t size) {
    return dev_read_min_zc(dev_pid, fd, info, offset, buf, size, 4194304);
}

int dev_read_dma(int dev_pid, int fd, fsinfo_t* info, off_t offset, void* buf, uint32_t size) {
    return dev_read_min_zc(dev_pid, fd, info, offset, buf, size, 128u * 1024u);
}

int dev_write(int dev_pid, int fd, fsinfo_t* info, off_t offset, const void* buf, uint32_t size) {
    int32_t shm_id = -1;
    void* shm = NULL;
    io_shm_t* io = NULL;
    /* zero-copy: a large write from a DMA-reachable caller buffer goes
     * straight to the device (shm_id=-2 sentinel), no shm bounce copy */
    ewokos_addr_t bphys = 0;
    int zc = (size >= 4194304 &&
            offset >= 0 && ((offset & 4095) == 0) &&
            ((size & 4095) == 0) &&
            dma_range_cached((ewokos_addr_t)buf, size, &bphys));
    if(zc) {
        /* Push CPU-written data out before the device reads it. */
        dev_dma_cache_sync((void*)buf, size, SYS_CACHE_OP_CLEAN);
        shm_id = -2;
    }
    else {
        if(size > SHM_MAX)
            size = SHM_MAX;
        if(size >= SHM_ON && fd >= 0 && fd < MAX_OPEN_FILE_PER_PROC) {
            io = &_io_shm[fd][IO_SHM_WRITE];
            pthread_mutex_lock(&io->lock);
            shm = get_io_shm(io, fd, IO_SHM_WRITE);
            if(shm != NULL) {
                shm_id = io->shm_id;
                memcpy(shm, buf, size);
            }
            else {
                pthread_mutex_unlock(&io->lock);
                io = NULL;
            }
        }
    }

    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->
        addi(&in, fd)->
        addi(&in, info->node)->
        addi64(&in, offset)->
        addi(&in, shm_id)->
        add(&in, info, sizeof(fsinfo_t));
    if(zc) {
        PF->addi(&in, size);
        PF->addi64(&in, bphys);
    }
    else if(shm_id == -1)
        PF->add(&in, buf, size);
    else
        PF->addi(&in, size);

    int res = -1;
    if(ipc_call(dev_pid, FS_CMD_WRITE, &in, &out) == 0) {
        int r = proto_read_int(&out);
        proto_read_to(&out, info, sizeof(fsinfo_t));
        res = r;
        if(r < 0 && out.size > out.offset) {
            errno = proto_read_int(&out);
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    if(io != NULL)
        pthread_mutex_unlock(&io->lock);
    return res;
}

int dev_create(int dev_pid, fsinfo_t* info_to, fsinfo_t* info) {
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, info_to->node)->addi(&in, info->node);

    int res = -1;
    if(ipc_call(dev_pid, FS_CMD_CREATE, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0)
            proto_read_to(&out, info, sizeof(fsinfo_t));
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int dev_poll(int dev_pid, int fd, fsinfo_t* info, uint32_t* events) {
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->
        addi(&in, fd)->
        addi(&in, info->node)->
        add(&in, info, sizeof(fsinfo_t));

    int res = -1;
    if(ipc_call(dev_pid, FS_CMD_POLL, &in, &out) == 0) {
        res = proto_read_int(&out);
        if(res == 0 && events != NULL) {
            *events = (uint32_t)proto_read_int(&out);
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int dev_fcntl(int dev_pid, int fd, fsinfo_t* info, int cmd, proto_t* arg_in, proto_t* arg_out) {
    proto_t in;
    PF->init(&in)->
        addi(&in, fd)->
        addi(&in, info->node)->
        addi(&in, cmd)->
        add(&in, info, sizeof(fsinfo_t));
    if(arg_in == NULL)
        PF->add(&in, NULL, 0);
    else
        PF->add(&in, arg_in->data, arg_in->size);

    int res = -1;
    proto_t out;
    PF->init(&out);
    if(arg_out == NULL)
        res = ipc_call(dev_pid, FS_CMD_CNTL, &in, NULL);
    else
        res = ipc_call(dev_pid, FS_CMD_CNTL, &in, &out);

    if(res == 0) {
        res = proto_read_int(&out);
        if(arg_out != NULL) {
            proto_read_to(&out, info, sizeof(fsinfo_t));
            int32_t sz;
            void *p = proto_read(&out, &sz);
            PF->copy(arg_out, p, sz);
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int dev_flush(int dev_pid, int fd, ewokos_addr_t node, int8_t wait) {
    proto_t in;
    PF->init(&in)->addi(&in, fd)->addi(&in, node);

    int res = -1;
    if(wait) {
        proto_t out;
        PF->init(&out);
        res = ipc_call(dev_pid, FS_CMD_FLUSH, &in, &out);
        /* Preserve the status-only API even when a driver returns a byte
         * count, but do not turn its negative result into success. */
        if(res == 0 && out.size >= sizeof(int32_t) && proto_read_int(&out) < 0)
            res = -1;
        PF->clear(&out);
    }
    else
        res = ipc_call(dev_pid, FS_CMD_FLUSH, &in, NULL);
    PF->clear(&in);
    return res;
}

int dev_shm(int dev_pid, int fd, ewokos_addr_t node, int* size) {
    proto_t in, out;
    PF->init(&out);
    PF->init(&in)->addi(&in, fd)->addi(&in, node);

    int32_t shm_id = -1;
    if(ipc_call(dev_pid, FS_CMD_SHM, &in, &out) == 0) {
        shm_id = proto_read_int(&out);
        if(size != NULL)
            *size = proto_read_int(&out);
    }
    PF->clear(&in);
    PF->clear(&out);
    return shm_id;
}

int dev_write_block(int pid, const void* buf, uint32_t size, int32_t index) {
    proto_t in, out;
    PF->init(&out);
    PF->format(&in, "m,i", buf, size, index);

    int res = -1;
    if(ipc_call(pid, FS_CMD_WRITE_BLOCK, &in, &out) == 0) {
        int r = proto_read_int(&out);
        res = r;
        if(res == -2) {
            errno = EAGAIN;
            res = -1;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    return res;
}

int dev_read_block(int pid, void* buf, uint32_t size, int32_t index) {
    int32_t shm_id = shmget(IPC_PRIVATE, size, 0666|IPC_CREAT);
    if(shm_id == -1) 
        return -1;
    void* shm = shmat(shm_id, 0, 0);
    if(shm == (void*)-1) {
        /* destroy the never-attached segment so it cannot leak */
        shmctl(shm_id, IPC_RMID, NULL);
        return 0;
    }

    proto_t in, out;
    PF->init(&out);
    PF->format(&in, "i,i,i", size, index, shm_id);

    int res = -1;
    if(ipc_call(pid, FS_CMD_READ_BLOCK, &in, &out) == 0) {
        int rd = proto_read_int(&out);
        res = rd;
        if(rd > 0) {
            memcpy(buf, shm, rd);
        }
        if(res == VFS_ERR_RETRY) {
            errno = EAGAIN;
            res = -1;
        }
    }
    PF->clear(&in);
    PF->clear(&out);
    shmdt(shm);
    return res;
}

int dev_cmd_cntl(const char* fname, int cmd, proto_t* in, proto_t* out) {
    return dev_cntl(fname, cmd, in, out);
}

#ifdef __cplusplus
}
#endif
