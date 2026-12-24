#include <ewoksys/vdevice.h>
#include <ewoksys/proc.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/vfs.h>
#include <pthread.h>
#include <string.h>
#include <sys/errno.h>
#include "ipc_route_cost.h"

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

/* Only private staging objects may outlive a call. Neither io_alloc nor
 * alignment consents to giving the peer permanent access to user pages. */
#define REGION_SLOTS 4
#define REGION_LIMIT (64u * 1024u)
typedef struct {
    ipc_buffer_t buffer;
    ipc_region_t region;
    ipc_conn_t conn;
    uint32_t rights;
    int busy, retired;
} region_slot_t;
static region_slot_t regions[REGION_SLOTS];
static ipc_router_region_stats_t region_stats;
static unsigned victim;
enum { DIRECT_LOAN = 1, STAGED_LOAN, REGION_READ };

/* Unlike temporary loans, a registered mapping can be reused only for
 * the exact same length. Keep several independent sizes per connection
 * and never allocate an entry for a late completion. Protected by lock. */
static struct {
    region_cost_t entries[REGION_SLOTS];
    unsigned next;
} read_costs[CACHE_SIZE];

static region_cost_t* read_cost(const ipc_io_request_t* q, int create) {
    unsigned index = q->generation % CACHE_SIZE;
    region_cost_t* row = read_costs[index].entries;
    for(unsigned i = 0; i < REGION_SLOTS; i++)
        if(row[i].generation == q->generation && row[i].size == q->size)
            return &row[i];
    return create ? &row[read_costs[index].next++ % REGION_SLOTS] : NULL;
}

/* Called under lock. A failed cancellation quarantines the mapping until
 * the kernel can revoke it. Never recycle it into the io_alloc pool. */
static int retire(region_slot_t* slot) {
    if(!slot->buffer.handle) return 0;
    slot->retired = 1;
    if(slot->busy) return -1;
    if(slot->conn) {
        int rc = ipc_region_unregister(slot->region);
        if(rc && rc != IPC_MSG_CLOSED) return -1;
        slot->conn = 0;
    }
    int rc = ipc_buffer_free(slot->buffer.handle);
    if(rc && rc != IPC_MSG_CLOSED) return -1;
    memset(slot, 0, sizeof(*slot));
    return 0;
}

static void invalidate_regions(ipc_conn_t conn) {
    for(unsigned i = 0; i < REGION_SLOTS; i++)
        if(!conn || regions[i].conn == conn)
            retire(&regions[i]);
}

/* Enable IPC_REGION_TRACE=1 for the 32 KiB synchronous ipcbench run.
 * ipc_region_call now fuses submission and waiting, so report one call
 * interval. Keep stamps local to the request and print only at trim. */
#if defined(IPC_REGION_TRACE) && IPC_REGION_TRACE
#include <stdio.h>
#define TRACE_ARG(arg) , arg
#define TRACE_MARK(i) do { if(trace && kernel_tic_nsec(&trace[i])) trace[i] = 0; } while(0)
static uint32_t spans[32][8];
static unsigned captured;

static void capture_region(const uint64_t* trace) {
    uint32_t row[8];
    for(unsigned i = 0; i < 8; i++) {
        if(!trace[i] || trace[i+1] < trace[i] || trace[i+1] - trace[i] > UINT32_MAX)
            return;
        row[i] = trace[i+1] - trace[i];
    }
    pthread_mutex_lock(&lock);
    if(captured < 32)
        memcpy(spans[captured++], row, sizeof(row));
    pthread_mutex_unlock(&lock);
}

static void report_regions(void) {
    uint32_t rows[32][8];
    int saved = errno;
    pthread_mutex_lock(&lock);
    unsigned n = captured;
    memcpy(rows, spans, n * sizeof(rows[0]));
    captured = 0;
    pthread_mutex_unlock(&lock);
    for(unsigned i = 0; i < n; i++) {
        uint32_t* a = rows[i];
        printf("region-ns: n=%u resolve=%u route=%u acquire=%u clear=%u call=%u stats=%u copy=%u release=%u\n",
            i, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]);
    }
    errno = saved;
}
#else
#define TRACE_ARG(arg)
#define TRACE_MARK(i) ((void)0)
#endif

void ipc_router_trim_regions(void) {
#if defined(IPC_REGION_TRACE) && IPC_REGION_TRACE
    report_regions();
#endif
    pthread_mutex_lock(&lock);
    invalidate_regions(0);
    memset(read_costs, 0, sizeof(read_costs));
    pthread_mutex_unlock(&lock);
}

void ipc_router_region_stats(ipc_router_region_stats_t* out) {
    if(!out) return;
    pthread_mutex_lock(&lock);
    *out = region_stats;
    pthread_mutex_unlock(&lock);
}

static region_slot_t* acquire_region(const ipc_io_request_t* q, uint32_t rights, int* hit) {
    ipc_conn_t conn = q->generation;
    uint32_t size = q->size;
    if(pthread_mutex_trylock(&lock)) return NULL;
    region_slot_t* slot = NULL;
    for(unsigned i = 0; i < REGION_SLOTS; i++) {
        region_slot_t* r = &regions[(victim+i) % REGION_SLOTS];
        if(r->busy) continue;
        if(!r->retired && r->conn == conn && r->rights == rights &&
                r->buffer.size == size) {
            slot = r;
            *hit = 1;
            break;
        }
        if(!slot || !r->buffer.handle) slot = r;
    }
    if(slot && !*hit) {
        victim = (slot - regions + 1) % REGION_SLOTS;
        if(retire(slot) || ipc_buffer_alloc(size, &slot->buffer) ||
                ipc_region_register(conn, slot->buffer.handle, rights, &slot->region)) {
            retire(slot);
            region_stats.failures++;
            if(q->exclusive == REGION_READ) {
                region_cost_t* c = read_cost(q, 0);
                if(c) region_reset(c, q->generation, q->size);
            }
            slot = NULL;
        } else {
            slot->conn = conn;
            slot->rights = rights;
            region_stats.registrations++;
        }
    }
    if(slot) slot->busy = 1;
    pthread_mutex_unlock(&lock);
    return slot;
}

static void release_region(ipc_io_pending_t* pending, int failed) {
    region_slot_t* slot = &regions[pending->region_slot - 1];
    pthread_mutex_lock(&lock);
    slot->busy = 0;
    if(failed || slot->retired) retire(slot);
    pthread_mutex_unlock(&lock);
    pending->region_slot = 0;
    pending->staging = NULL;
}

int ipc_router_set_mode(int value) {
    if(value < IPC_MODE_AUTO || value > IPC_MODE_REGION) {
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
/* Keep allocation and copy costs out of the direct-loan measurements. */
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

static ipc_route_t adaptive_read(ipc_io_request_t* q) {
    if(pthread_mutex_trylock(&lock))
        return IPC_ROUTE_SHM;
    unsigned choice = region_choice(read_cost(q, 1), q->generation, q->size);
    pthread_mutex_unlock(&lock);
    q->exclusive = REGION_READ;
    kernel_tic_nsec(&q->started);
    return choice ? IPC_ROUTE_BORROW : IPC_ROUTE_SHM;
}

static ipc_route_t adaptive(ipc_io_request_t* q, ipc_route_t initial) {
    int small = initial == IPC_ROUTE_INLINE;
    if(block_op(q->operation) || q->fd < 0 || q->fd >= MAX_OPEN_FILE_PER_PROC ||
            !(q->features & q->operation) ||
            (!small && (!q->exclusive || q->size < 4096 || q->size > 1024*1024 ||
                        !(q->features & IPC_IO_BORROW))) || pthread_mutex_trylock(&lock))
        return initial;
    route_cost_t* c = cost_slot(q);
    unsigned choice = route_choice(c, q->generation, small || initial == IPC_ROUTE_BORROW);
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
    if(q->exclusive == REGION_READ) {
        region_cost_t* c = read_cost(q, 0);
        if(c && (route == IPC_ROUTE_SHM || route == IPC_ROUTE_BORROW))
            region_observe(c, q->generation, q->size, route == IPC_ROUTE_BORROW, end - q->started);
    } else {
        unsigned i = route == IPC_ROUTE_BORROW || route == IPC_ROUTE_INLINE;
        route_observe(cost_slot(q), q->generation, i, (end - q->started + 999) / 1000);
    }
    pthread_mutex_unlock(&lock);
}

void ipc_router_reset_child(void) {
    lock = PTHREAD_MUTEX_INITIALIZER;
    memset(regions, 0, sizeof(regions));
    memset(&region_stats, 0, sizeof(region_stats));
    victim = 0;
    memset(cache, 0, sizeof(cache));
    memset(costs, 0, sizeof(costs));
    memset(read_costs, 0, sizeof(read_costs));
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

/* A cached connection is only a hint. Packet admission checks its
 * non-recycled ID, endpoint and current authority before delivery. Only
 * reads may defer revalidation: a write would copy private input into a
 * peer-visible mapping before the kernel could reject the submission. */
static int lookup_service(int pid, int fd, ipc_service_t* out, uint32_t read_size) {
    if(ipc_router_get_mode() == IPC_MODE_LEGACY) return IPC_MSG_CLOSED;
    unsigned idx = (unsigned)fd % CACHE_SIZE;
    if(!out || pid < 0)
        return IPC_MSG_INVALID;
    if(pthread_mutex_trylock(&lock))
        return IPC_MSG_BUSY;
    ipc_service_t* s = &cache[idx].service;
    if(cache[idx].pid != pid) {
        if(s->conn) {
            invalidate_regions(s->conn);
            ipc_disconnect(s->conn);
        }
        memset(s, 0, sizeof(*s));
        cache[idx].pid = pid;
    }
    ipc_conn_t old = s->conn;
    if(read_size && old && (s->features & IPC_SERVICE_REGION)) {
        for(unsigned i = 0; i < REGION_SLOTS; i++) {
            const region_slot_t* slot = &regions[i];
            if(!slot->retired && !slot->busy && slot->conn == old &&
                    slot->rights == IPC_BUFFER_RW && slot->buffer.size == read_size) {
                *out = *s;
                pthread_mutex_unlock(&lock);
                return 0;
            }
        }
    }
    int rc = ipc_resolve(pid, s);
    if(old && (rc || old != s->conn)) invalidate_regions(old);
    if(!rc)
        *out = *s;
    pthread_mutex_unlock(&lock);
    return rc;
}

int ipc_router_service(int pid, int fd, ipc_service_t* out) {
    return lookup_service(pid, fd, out, 0);
}

int ipc_router_threshold(uint32_t bytes) {
    if(bytes < 1024 || bytes > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    pthread_mutex_lock(&lock);
    memset(costs, 0, sizeof(costs));
    memset(read_costs, 0, sizeof(read_costs));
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

/* A non-NULL completion requests a synchronous Region round trip.
 * AIO always uses separate submission and collection. */
static int begin_io(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* q, ipc_io_pending_t* pending, int* completion TRACE_ARG(uint64_t* trace)) {
    ipc_service_t service;
    ipc_buffer_t b = {0};
    if(!data || !q->size || q->dma || q->size > IPC_BUFFER_MAX_SIZE)
        return 0;
    int policy = ipc_router_get_mode();
#if defined(IPC_REGION_TRACE) && IPC_REGION_TRACE
    if(policy != IPC_MODE_REGION || q->size != 32768 || q->operation != IPC_IO_READ)
        trace = NULL;
#endif
    TRACE_MARK(0);
    uint32_t read_size = policy != IPC_MODE_PACKET && q->operation == IPC_IO_READ &&
        q->size > IPC_IO_INLINE_MAX && q->size <= REGION_LIMIT ? q->size : 0;
    if(policy == IPC_MODE_LEGACY || lookup_service(pid, fd, &service, read_size))
        return 0;
    TRACE_MARK(1);
    q->features = service.features;
    q->generation = service.conn;
    if(!(q->features & q->operation) || (q->features & q->required) != q->required)
        return 0;
    int stream = q->features & IPC_IO_STREAM;
    int writing = write_op(q->operation);
    int stage = 0, query = 0;
    if(q->size > IPC_IO_INLINE_MAX) {
        if(!(q->features & IPC_IO_BORROW)) return 0;
        query = ipc_memory_query(data, q->size, &b);
        if(query) {
            if(!(q->features & IPC_IO_STAGE) ||
                    (!stream && !block_op(q->operation) && q->operation != IPC_IO_LIST &&
                     policy == IPC_MODE_AUTO && q->size < __atomic_load_n(&threshold, __ATOMIC_RELAXED)))
                return 0;
            stage = 1;
        }
        q->exclusive = stage ? STAGED_LOAN : DIRECT_LOAN;
    }
    ipc_route_t route = ipc_router_select(q);
    if(policy == IPC_MODE_PACKET || policy == IPC_MODE_REGION || stream || q->operation == IPC_IO_LIST) {
        if(q->exclusive) route = IPC_ROUTE_BORROW;
    } else if(completion && stage && read_size && info && FS_IS_TYPE(info->type, FS_TYPE_FILE) &&
            (service.features & IPC_SERVICE_REGION) && q->fd >= 0 && q->fd < MAX_OPEN_FILE_PER_PROC) {
        /* A busy managed buffer is not an ordinary heap sample. */
        if(query != IPC_MSG_INVALID) return 0;
        route = adaptive_read(q);
    } else route = adaptive(q, route);
    if(route != IPC_ROUTE_INLINE && route != IPC_ROUTE_BORROW) return 0;
    ipc_packet_t* pkt = &pending->packet;
    memset(pending, 0, sizeof(*pending));
    pending->route = route;
    ipc_io_header_t h = {.fd = fd, .size = q->size, .offset = offset};
    if(info)
        h.info = *info;
    pkt->env.msg.opcode = q->operation;
    pkt->length = sizeof(h);
    memcpy(pkt->data, &h, sizeof(h));
    if(stage && policy != IPC_MODE_PACKET && (service.features & IPC_SERVICE_REGION) &&
            q->size <= REGION_LIMIT) {
        int hit = 0;
        pkt->rights = writing ? IPC_BUFFER_READ : IPC_BUFFER_RW;
        TRACE_MARK(2);
        region_slot_t* slot = acquire_region(q, pkt->rights, &hit);
        if(slot) {
            pending->region_slot = slot - regions + 1;
            pending->staging = slot->buffer.addr;
            TRACE_MARK(3);
            if(writing)
                memcpy(pending->staging, data, q->size);
            else
                memset(pending->staging, 0, slot->buffer.capacity);
            kernel_tic_nsec(&pending->start);
            TRACE_MARK(4);
            int rc = completion ?
                ipc_region_call(service.conn, pkt, slot->region, 0, q->size) :
                ipc_region_submit(service.conn, pkt, slot->region, 0, q->size);
            TRACE_MARK(5);
            /* Once the kernel has published a ticket, even an error on
             * return is final. Never send a second write via legacy I/O. */
            int accepted = !rc || (completion && pkt->env.reply);
            if(completion) *completion = rc;
            pthread_mutex_lock(&lock);
            if(q->exclusive == REGION_READ && (!accepted || !hit)) {
                region_cost_t* c = read_cost(q, 0);
                if(c && !accepted) region_reset(c, q->generation, q->size);
                else if(c) region_cold(c, q->generation, q->size);
            }
            if(!accepted) region_stats.failures++;
            else {
                region_stats.submissions++;
                region_stats.hits += hit;
            }
            pthread_mutex_unlock(&lock);
            if(accepted) return 1;
            release_region(pending, 1);
        }
        /* Never count a temporary loan as a Region sample. */
        if(slot || q->exclusive == REGION_READ) {
            q->started = 0;
            ADD(counters[route].fallback, 1);
            return 0;
        }
    }
    if(stage) {
        pending->staging = io_alloc(q->size);
        if(!pending->staging || ipc_memory_query(pending->staging, q->size, &b)) {
            io_free(pending->staging);
            ADD(counters[route].fallback, 1);
            return 0;
        }
        if(writing) memcpy(pending->staging, data, q->size);
    }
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

int ipc_router_begin(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* q, ipc_io_pending_t* pending) {
    return begin_io(pid, fd, info, offset, data, q, pending, NULL TRACE_ARG(NULL));
}

static int finish_io(ipc_io_pending_t* pending, ipc_io_request_t* q,
        fsinfo_t* info, void* data, int rc TRACE_ARG(uint64_t* trace)) {
    ipc_packet_t* pkt = &pending->packet;
    ipc_route_t route = pending->route;
    ipc_io_header_t h;
    int result;
    /* No replay beyond this point, even on close or malformed replies. */
    result = -1;
    TRACE_MARK(6);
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
    TRACE_MARK(7);
    int saved = errno;
    if(pending->region_slot)
        release_region(pending, rc != 0);
    else
        io_free(pending->staging);
    pending->staging = NULL;
    errno = saved;
    uint64_t end, start = pending->start;
    unsigned us = start && !kernel_tic_nsec(&end) && end >= start ? (end-start+999)/1000 : 0;
    ipc_router_sample(q, route, result);
    ipc_router_measure(route, result, 0, us);
#if defined(IPC_REGION_TRACE) && IPC_REGION_TRACE
    if(trace) {
        TRACE_MARK(8);
        capture_region(trace);
    }
#endif
    return result;
}

int ipc_router_finish(ipc_io_pending_t* pending, ipc_io_request_t* q,
        fsinfo_t* info, void* data) {
    return finish_io(pending, q, info, data, ipc_packet_wait(&pending->packet) TRACE_ARG(NULL));
}

int ipc_router_io(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* q, int* result) {
    ipc_io_pending_t pending;
    int completion = 0;
#if defined(IPC_REGION_TRACE) && IPC_REGION_TRACE
    uint64_t trace[9] = {0};
#endif
    if(!begin_io(pid, fd, info, offset, data, q, &pending, &completion TRACE_ARG(trace))) {
        /* Re-select only the legacy transports in dev_read/dev_write. */
        q->features = 0;
        return 0;
    }
    if(!pending.region_slot) completion = ipc_packet_wait(&pending.packet);
    *result = finish_io(&pending, q, info, data, completion TRACE_ARG(trace[0] && pending.region_slot ? trace : NULL));
    return 1;
}
