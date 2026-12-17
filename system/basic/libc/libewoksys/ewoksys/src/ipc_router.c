#include <ewoksys/vdevice.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vfs.h>
#include <pthread.h>
#include <string.h>
#include <sys/errno.h>

/* The registry contains only explicit io_alloc objects. Alignment alone
 * never grants permission to expose an application page. */
#define POOL_LIMIT 4
#define CACHE_SIZE 16
typedef struct {
    ipc_buffer_t b;
    int idle;
} entry_t;
static entry_t objects[IPC_BUFFER_MAX_COUNT];
static struct {
    int pid;
    ipc_service_t service;
} cache[CACHE_SIZE];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static ipc_route_stats_t counters[IPC_ROUTE_COUNT];
static uint32_t threshold = 16384;
static int mode;

int ipc_router_set_mode(int value) {
    if(value < IPC_MODE_AUTO || value > IPC_MODE_PACKET) {
        errno = EINVAL;
        return -1;
    }
    return __atomic_exchange_n(&mode, value, __ATOMIC_ACQ_REL);
}

int ipc_router_get_mode(void) {
    return __atomic_load_n(&mode, __ATOMIC_ACQUIRE);
}

static int block_op(unsigned op) {
    return op == IPC_IO_BLOCK || op == IPC_IO_BLOCK_WRITE;
}

static int write_op(unsigned op) {
    return op == IPC_IO_WRITE || op == IPC_IO_BLOCK_WRITE;
}

/* Learn only from completed, equivalent whole-object transfers. Each
 * measurement is a real request. Never issue an extra write to probe cost.
 * Separate generations, directions and size buckets. A 12.5% margin avoids
 * switching back and forth on timer noise. */
typedef struct {
    ipc_conn_t generation;
    uint32_t mean[2], samples[2], attempts;
    int prefer;
} route_cost_t;
/* Keep allocation and copy costs out of the direct-loan measurements. */
enum { DIRECT_LOAN = 1, STAGED_LOAN };
static route_cost_t costs[CACHE_SIZE][2][2][13];

static route_cost_t* cost_slot(const ipc_io_request_t* q) {
    unsigned bucket = 0;
    if(q->size <= IPC_IO_INLINE_MAX) {
        bucket = q->size <= 64 ? 0 : q->size < 256 ? 1 : q->size == 256 ? 2 : 3;
    }
    else {
        bucket = 4;
        while(bucket < 12 && q->size > (4096u << (bucket - 4)))
            bucket++;
    }
    return &costs[q->generation % CACHE_SIZE][q->operation == IPC_IO_WRITE]
                 [q->exclusive == STAGED_LOAN][bucket];
}

static ipc_route_t adaptive(ipc_io_request_t* q, ipc_route_t initial) {
    int small = initial == IPC_ROUTE_INLINE;
    if(block_op(q->operation) || q->fd < 0 || q->fd >= MAX_OPEN_FILE_PER_PROC ||
            !(q->features & q->operation) ||
            (!small && (!q->exclusive || q->size < 4096 || q->size > 1024*1024 ||
                        !(q->features & IPC_IO_BORROW))) || pthread_mutex_trylock(&lock))
        return initial;
    route_cost_t* c = cost_slot(q);
    if(c->generation != q->generation) {
        memset(c, 0, sizeof(*c));
        c->generation = q->generation;
        c->prefer = small || initial == IPC_ROUTE_BORROW;
    }
    unsigned choice = c->prefer;
    c->attempts++;
    if(c->samples[choice] >= 4 && (c->samples[!choice] < 4 || !(c->attempts % 32)))
        choice = !choice;
    pthread_mutex_unlock(&lock);
    kernel_tic_nsec(&q->started);
    if(small)
        return choice ? IPC_ROUTE_INLINE : IPC_ROUTE_PROTO; /* legacy reselects SHM if needed */
    return choice ? IPC_ROUTE_BORROW : IPC_ROUTE_SHM;
}

void ipc_router_sample(const ipc_io_request_t* q, ipc_route_t route, int result) {
    uint64_t end;
    if(!q->started || result != (int)q->size ||
            (route != IPC_ROUTE_BORROW && route != IPC_ROUTE_SHM &&
             route != IPC_ROUTE_INLINE && route != IPC_ROUTE_PROTO) ||
            kernel_tic_nsec(&end) || end <= q->started || end - q->started > 1000000000 ||
            pthread_mutex_trylock(&lock))
        return;
    route_cost_t* c = cost_slot(q);
    if(c->generation == q->generation) {
        unsigned i = route == IPC_ROUTE_BORROW || route == IPC_ROUTE_INLINE;
        uint32_t us = (end - q->started + 999) / 1000;
        c->mean[i] = c->samples[i] ? (7*c->mean[i] + us + 4)/8 : us;
        c->samples[i]++;
        if(c->samples[0] >= 4 && c->samples[1] >= 4 &&
                c->mean[!c->prefer]*8 < c->mean[c->prefer]*7)
            c->prefer = !c->prefer;
    }
    pthread_mutex_unlock(&lock);
}

void ipc_router_reset_child(void) {
    lock = PTHREAD_MUTEX_INITIALIZER;
    memset(cache, 0, sizeof(cache));
    memset(costs, 0, sizeof(costs));
    memset(objects, 0, sizeof(objects));
    memset(counters, 0, sizeof(counters));
}

void* io_alloc(size_t size) {
    if(!size || size > IPC_BUFFER_MAX_SIZE)
        return NULL;
    pthread_mutex_lock(&lock);
    entry_t* spare = NULL;
    entry_t* recycle = NULL;
    void* result = NULL;
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++) {
        entry_t* e = &objects[i];
        if(!e->b.handle)
            spare = e;
        if(!e->idle)
            continue;
        recycle = e;
        if(e->b.size == size && ipc_buffer_map(e->b.handle, IPC_BUFFER_RW, &e->b) == 0) {
            e->idle = 0;
            memset(e->b.addr, 0, e->b.capacity);
            result = e->b.addr;
            goto done;
        }
    }
    if(!spare && recycle && ipc_buffer_free(recycle->b.handle) == 0) {
        memset(recycle, 0, sizeof(*recycle));
        spare = recycle;
    }
    if(spare && ipc_buffer_alloc(size, &spare->b) == 0)
        result = spare->b.addr;
done:
    pthread_mutex_unlock(&lock);
    return result;
}

int io_free(void* ptr) {
    if(!ptr)
        return 0;
    pthread_mutex_lock(&lock);
    int rc = IPC_MSG_INVALID;
    unsigned idle = 0;
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++)
        idle += objects[i].idle;
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++) {
        entry_t* e = &objects[i];
        if(e->idle || e->b.addr != ptr)
            continue;
        ipc_buffer_t current;
        rc = ipc_buffer_info(e->b.handle, &current);
        if(rc)
            break;
        if(current.map_refs != 1) {
            rc = IPC_MSG_BUSY;
            break;
        }
        if(idle < POOL_LIMIT && current.capacity <= 1024*1024) {
            rc = ipc_buffer_unmap(current.handle);
            if(!rc)
                e->idle = 1;
        }
        else if(!(rc = ipc_buffer_free(current.handle)))
            memset(e, 0, sizeof(*e));
        break;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

int ipc_memory_query(const void* ptr, size_t size, ipc_buffer_t* info) {
    if(!ptr || !size || !info)
        return IPC_MSG_INVALID;
    if(pthread_mutex_trylock(&lock))
        return IPC_MSG_BUSY;
    int rc = IPC_MSG_INVALID;
    for(unsigned i = 0; i < IPC_BUFFER_MAX_COUNT; i++) {
        entry_t* e = &objects[i];
        if(e->idle || e->b.addr != ptr || e->b.size != size)
            continue;
        rc = ipc_buffer_info(e->b.handle, info);
        if(!rc && (info->addr != ptr || info->map_refs != 1 || info->rights != IPC_BUFFER_RW))
            rc = IPC_MSG_BUSY;
        break;
    }
    pthread_mutex_unlock(&lock);
    return rc;
}

/* FD-indexed hint, always revalidated by the kernel against the target
 * address space. No locks held during submission, waits or driver calls. */
int ipc_router_service(int pid, int fd, ipc_service_t* out) {
    if(ipc_router_get_mode() == IPC_MODE_LEGACY) return IPC_MSG_CLOSED;
    unsigned idx = (unsigned)fd % CACHE_SIZE;
    if(!out || pid < 0)
        return IPC_MSG_INVALID;
    if(pthread_mutex_trylock(&lock))
        return IPC_MSG_BUSY;
    ipc_service_t* s = &cache[idx].service;
    if(cache[idx].pid != pid) {
        if(s->conn)
            ipc_disconnect(s->conn);
        memset(s, 0, sizeof(*s));
        cache[idx].pid = pid;
    }
    int rc = ipc_resolve(pid, s);
    if(!rc)
        *out = *s;
    pthread_mutex_unlock(&lock);
    return rc;
}

int ipc_router_threshold(uint32_t bytes) {
    if(bytes < 1024 || bytes > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    pthread_mutex_lock(&lock);
    memset(costs, 0, sizeof(costs));
    __atomic_store_n(&threshold, bytes, __ATOMIC_RELAXED);
    pthread_mutex_unlock(&lock);
    return 0;
}

ipc_route_t ipc_router_select(const ipc_io_request_t* q) {
    int block = block_op(q->operation);
    if(q->dma && !block && q->size >= 4194304)
        return IPC_ROUTE_DMA;
    if(q->features & q->operation) {
        if(q->exclusive && (q->features & IPC_IO_BORROW) &&
                (block || q->size >= __atomic_load_n(&threshold, __ATOMIC_RELAXED)))
            return IPC_ROUTE_BORROW;
        if(q->size && q->size <= IPC_IO_INLINE_MAX && (q->features & IPC_IO_INLINE))
            return IPC_ROUTE_INLINE;
    }
    if(block || (q->fd >= 0 && q->fd < MAX_OPEN_FILE_PER_PROC &&
            (q->size > 256 || (q->operation == IPC_IO_WRITE && q->size == 256))))
        return IPC_ROUTE_SHM;
    return IPC_ROUTE_PROTO;
}

#define ADD(field, value) __atomic_fetch_add(&(field), (value), __ATOMIC_RELAXED)
void ipc_router_record(ipc_route_t route, int result, int fallback) {
    if((unsigned)route >= IPC_ROUTE_COUNT)
        return;
    ipc_route_stats_t* s = &counters[route];
    ADD(s->calls, 1);
    if(result < 0)
        ADD(s->failures, 1);
    else
        ADD(s->bytes, result);
    if(fallback)
        ADD(s->fallback, 1);
}

void ipc_router_measure(ipc_route_t route, int result, int fallback, unsigned us) {
    ipc_router_record(route, result, fallback);
    if(!us || (unsigned)route >= IPC_ROUTE_COUNT) return;
    ipc_route_stats_t* s = &counters[route];
    unsigned prev = __atomic_load_n(&s->average_us, __ATOMIC_RELAXED);
    __atomic_store_n(&s->average_us, prev ? prev - prev/8 + us/8 : us, __ATOMIC_RELAXED);
    ADD(s->samples, 1);
}

void ipc_router_stats(ipc_route_stats_t* out) {
    if(!out)
        return;
    for(unsigned i = 0; i < IPC_ROUTE_COUNT; i++) {
#define LOAD(f) out[i].f = __atomic_load_n(&counters[i].f, __ATOMIC_RELAXED)
        LOAD(calls); LOAD(bytes); LOAD(failures); LOAD(fallback);
        LOAD(samples); LOAD(average_us);
#undef LOAD
    }
}

int ipc_router_begin(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* q, ipc_io_pending_t* pending) {
    ipc_service_t service;
    ipc_buffer_t b = {0};
    if(!data || !q->size || q->dma || q->size > IPC_BUFFER_MAX_SIZE)
        return 0;
    int policy = ipc_router_get_mode();
    if(policy == IPC_MODE_LEGACY || ipc_router_service(pid, fd, &service))
        return 0;
    q->features = service.features;
    q->generation = service.conn;
    if(!(q->features & q->operation) || (q->features & q->required) != q->required)
        return 0;
    int stream = q->features & IPC_IO_STREAM;
    int writing = write_op(q->operation);
    int stage = 0;
    if(q->size > IPC_IO_INLINE_MAX) {
        if(!(q->features & IPC_IO_BORROW)) return 0;
        if(ipc_memory_query(data, q->size, &b)) {
            if(!(q->features & IPC_IO_STAGE) ||
                    (!stream && !block_op(q->operation) && q->operation != IPC_IO_LIST &&
                     policy == IPC_MODE_AUTO && q->size < __atomic_load_n(&threshold, __ATOMIC_RELAXED)))
                return 0;
            stage = 1;
        }
        q->exclusive = stage ? STAGED_LOAN : DIRECT_LOAN;
    }
    ipc_route_t route = ipc_router_select(q);
    if(policy == IPC_MODE_PACKET || stream || q->operation == IPC_IO_LIST) {
        if(q->exclusive) route = IPC_ROUTE_BORROW;
    } else route = adaptive(q, route);
    if(route != IPC_ROUTE_INLINE && route != IPC_ROUTE_BORROW) return 0;
    ipc_packet_t* pkt = &pending->packet;
    memset(pending, 0, sizeof(*pending));
    pending->route = route;
    if(stage) {
        pending->staging = io_alloc(q->size);
        if(!pending->staging || ipc_memory_query(pending->staging, q->size, &b)) {
            io_free(pending->staging);
            ADD(counters[route].fallback, 1);
            return 0;
        }
        if(writing) memcpy(pending->staging, data, q->size);
    }
    ipc_io_header_t h = {.fd = fd, .size = q->size, .offset = offset};
    if(info)
        h.info = *info;
    pkt->env.msg.opcode = q->operation;
    pkt->length = sizeof(h);
    memcpy(pkt->data, &h, sizeof(h));
    if(route == IPC_ROUTE_BORROW) {
        pkt->handle = b.handle;
        pkt->rights = writing ? IPC_BUFFER_READ : IPC_BUFFER_RW;
    }
    else if(writing) {
        memcpy(pkt->data + sizeof(h), data, q->size);
        pkt->length += q->size;
    }
    kernel_tic_nsec(&pending->start);
    if(ipc_packet_submit(service.conn, pkt)) {
        io_free(pending->staging);
        q->started = 0;
        ADD(counters[route].fallback, 1);
        return 0;
    }
    return 1;
}

int ipc_router_finish(ipc_io_pending_t* pending, ipc_io_request_t* q,
        fsinfo_t* info, void* data) {
    ipc_packet_t* pkt = &pending->packet;
    ipc_route_t route = pending->route;
    ipc_io_header_t h;
    int result;
    /* No replay beyond this point, even on close or malformed replies. */
    result = -1;
    int rc = ipc_packet_wait(pkt);
    if(rc || pkt->length < sizeof(h) || pkt->result > (int)q->size)
        errno = EIO;
    else {
        memcpy(&h, pkt->data, sizeof(h));
        if(pkt->result > 0 && route == IPC_ROUTE_INLINE && !write_op(q->operation) &&
                pkt->length - sizeof(h) < (unsigned)pkt->result)
            errno = EIO;
        else {
            if(q->operation == IPC_IO_WRITE && info)
                *info = h.info;
            if(pkt->result > 0 && route == IPC_ROUTE_INLINE && !write_op(q->operation))
                memcpy(data, pkt->data + sizeof(h), pkt->result);
            if(pkt->result > 0 && pending->staging && !write_op(q->operation))
                memcpy(data, pending->staging, pkt->result);
            result = pkt->result;
            if(result < 0)
                errno = result == VFS_ERR_RETRY ? EAGAIN : h.error;
        }
    }
    int saved = errno;
    io_free(pending->staging);
    pending->staging = NULL;
    errno = saved;
    uint64_t end, start = pending->start;
    unsigned us = start && !kernel_tic_nsec(&end) && end >= start ? (end-start+999)/1000 : 0;
    ipc_router_sample(q, route, result);
    ipc_router_measure(route, result, 0, us);
    return result;
}

int ipc_router_io(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* q, int* result) {
    ipc_io_pending_t pending;
    if(!ipc_router_begin(pid, fd, info, offset, data, q, &pending)) {
        /* Re-select only the legacy transports in dev_read/dev_write. */
        q->features = 0;
        return 0;
    }
    *result = ipc_router_finish(&pending, q, info, data);
    return 1;
}
