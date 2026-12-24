#include <ewoksys/posix_ipc.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_router.h>
#include <pthread.h>
#include <string.h>
#include <ewoksys/kernel_tic.h>
#include <ewoksys/syscall.h>
#include <ewoksys/vfs.h>
#include <aio.h>
#include <poll.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <time.h>
#include <stdlib.h>

int px_fail(int error) {
    errno = error;
    return -1;
}

static int translate(int rc) {
    static const int errors[] = {
        EBADF, EINVAL, EMFILE, ENOMEM, EEXIST, ENOENT, EACCES, EMSGSIZE,
        EAGAIN, EAGAIN, EPIPE, EFAULT, EADDRINUSE, ECONNREFUSED, EISCONN,
        ENOTCONN, ENOTSUP, EBUSY, EPROTOTYPE
    };
    if(rc == IPC_MSG_BUSY)
        return px_fail(EBUSY);
    if(rc == IPC_MSG_NOMEM)
        return px_fail(ENOMEM);
    return px_fail(rc <= -PX_BAD && rc >= -PX_TYPE ? errors[-rc-PX_BAD] : EIO);
}

uint64_t px_now(void) {
    uint64_t t = 0;
    kernel_tic(NULL, &t);
    return t;
}

int px_epoch(uint32_t* value) {
    int rc = syscall3(SYS_IPC_MSG, EWOK_MB_EPOCH, 0, (ewokos_addr_t)value);
    return rc < 0 ? translate(rc) : 0;
}

int px_sleep(uint32_t epoch, uint64_t deadline) {
    int rc = syscall3(SYS_IPC_MSG, EWOK_MB_SLEEP, epoch, (ewokos_addr_t)&deadline);
    return rc == IPC_MSG_AGAIN || !rc ? 0 : translate(rc);
}

int ipc_transport_stats(ipc_transport_stats_t* out) {
    px_req_t q = {.data=(ewokos_addr_t)out};
    return out ? px_call(PX_STATS, &q, NULL) : px_fail(EINVAL);
}

int ipc_transport_trim(void) {
    px_req_t q = {0};
    return px_call(PX_TRIM, &q, NULL);
}

int px_watch(uint32_t epoch, uint64_t deadline, const px_key_t* keys, unsigned count) {
    px_watch_t req = {deadline, (ewokos_addr_t)keys, count};
    int rc = syscall3(SYS_IPC_MSG, EWOK_MB_WATCH, epoch, (ewokos_addr_t)&req);
    return rc == IPC_MSG_AGAIN || !rc ? 0 : translate(rc);
}

void px_signal(unsigned type, ewokos_addr_t id, unsigned events) {
    px_req_t q = {.mode=type, .data=id, .flags=events};
    px_call(PX_PULSE, &q, NULL);
}

void px_event(void) {
    px_req_t q = {0};
    px_call(PX_PULSE, &q, NULL);
}

/* Learn on real, successful sends only. Queue saturation and blocking
 * delay are excluded. A handle is never recycled by the kernel. */
typedef struct {
    int id;
    uint32_t mean[2], count[2], trials, preferred;
} cost_t;
static cost_t costs[16][4];
static pthread_mutex_t cost_lock = PTHREAD_MUTEX_INITIALIZER;

static unsigned choose(px_req_t* q, unsigned bytes, int completed, unsigned us) {
    unsigned kind = q->flags & PX_QUEUE ? PX_SHARED : PX_RING;
    unsigned initial = bytes >= (kind == PX_SHARED ? 1024u : 4096u);
    if(bytes <= IPC_INLINE_MAX || pthread_mutex_trylock(&cost_lock))
        return initial ? kind : PX_COPY;
    unsigned bucket = bytes <= 1024 ? 0 : bytes <= 4096 ? 1 : bytes <= 8192 ? 2 : 3;
    cost_t* c = &costs[(unsigned)q->handle % 16][bucket];
    if(c->id != q->handle)
        *c = (cost_t){.id=q->handle, .preferred=initial};
    unsigned which = c->preferred;
    if(completed) {
        unsigned i = q->route != PX_COPY;
        c->mean[i] = c->count[i] ? (7*c->mean[i]+us+4)/8 : us;
        c->count[i]++;
        if(c->count[0] >= 4 && c->count[1] >= 4 && c->mean[!which]*8 < c->mean[which]*7)
            c->preferred = !which;
    } else if(c->count[which] >= 4 && (c->count[!which] < 4 || !(++c->trials % 32)))
        which = !which;
    pthread_mutex_unlock(&cost_lock);
    return which ? kind : PX_COPY;
}

void px_cost_child(void) {
    cost_lock = PTHREAD_MUTEX_INITIALIZER;
    memset(costs, 0, sizeof(costs));
}

/* On contention sample the epoch BEFORE retrying the predicate. A concurrent
 * producer between that retry and sleep makes the kernel skip the park. */
int px_call(unsigned op, px_req_t* q, const struct timespec* absolute) {
    int retry = 0;
    unsigned want = op == PX_SEND ? choose(q, q->length, 0, 0) : PX_COPY;
    if(op == PX_SEND || op == PX_RECV) q->route = want;
    uint32_t epoch = 0;
    for(;;) {
        if(retry && px_epoch(&epoch))
            return -1;
        uint64_t start = 0, end;
        if(op == PX_SEND && q->length > IPC_INLINE_MAX) kernel_tic_nsec(&start);
        int rc = syscall3(SYS_IPC_MSG, EWOK_MB_POSIX, op, (ewokos_addr_t)q);
        if(rc >= 0 && (op == PX_SEND || op == PX_RECV)) {
            unsigned bytes = op == PX_SEND && (q->flags & PX_QUEUE) ? q->length : (unsigned)rc;
            ipc_route_t route = q->route == PX_RING ? IPC_ROUTE_RING :
                q->route == PX_SHARED ? IPC_ROUTE_SHM :
                bytes <= IPC_INLINE_MAX ? IPC_ROUTE_INLINE : IPC_ROUTE_PROTO;
            unsigned us = 0;
            if(start && bytes == q->length && !kernel_tic_nsec(&end) && end > start &&
                    end-start < 1000000000ULL) {
                us = (end-start+999)/1000;
                choose(q, bytes, 1, us);
            }
            ipc_router_measure(route, bytes, want && q->route != want, us);
        }
        if(rc != -PX_BLOCK)
            return rc < 0 ? translate(rc) : rc;
        if(!retry) {
            retry = 1;
            continue;
        }
        uint64_t deadline = 0;
        if(absolute) {
            struct timespec now;
            if(absolute->tv_nsec < 0 || absolute->tv_nsec >= 1000000000L)
                return px_fail(EINVAL);
            if(clock_gettime(CLOCK_REALTIME, &now))
                return -1;
            if(absolute->tv_sec < now.tv_sec || (absolute->tv_sec == now.tv_sec &&
                    absolute->tv_nsec <= now.tv_nsec))
                return px_fail(ETIMEDOUT);
            /* Bound rechecks so a realtime adjustment is observed. */
            uint64_t secs = (uint64_t)absolute->tv_sec - (uint64_t)now.tv_sec;
            long ns = secs > 1 ? 1000000000L :
                (long)secs*1000000000L + absolute->tv_nsec - now.tv_nsec;
            deadline = px_now() + (ns + 999)/1000;
        }
        px_key_t key = {q->handle, PX_OBJECT,
            op == PX_SEND || op == PX_MOVE ? PX_WRITE : PX_READ};
        if(op == PX_CONNECT) key = (px_key_t){q->route, PX_LISTENER, PX_WRITE};
        if(px_watch(epoch, deadline, &key, 1))
            return -1;
    }
}

/* Reserve a real VFS descriptor so open, fork, dup and select use the
 * same descriptor namespace. No socket payload is sent to the placeholder. */
static int local[MAX_OPEN_FILE_PER_PROC];

int px_local(int fd) {
    return (unsigned)fd < MAX_OPEN_FILE_PER_PROC ?
        __atomic_load_n(&local[fd], __ATOMIC_ACQUIRE) : 0;
}

int px_adopt(int handle) {
    int fd = open("/dev/null", O_RDWR);
    if((unsigned)fd >= MAX_OPEN_FILE_PER_PROC) {
        px_req_t q = {.handle=handle};
        px_call(PX_CLOSE, &q, NULL);
        if(fd >= 0)
            close(fd);
        return px_fail(EMFILE);
    }
    __atomic_store_n(&local[fd], handle, __ATOMIC_RELEASE);
    return fd;
}

void px_forget(int fd) {
    if((unsigned)fd >= MAX_OPEN_FILE_PER_PROC)
        return;
    px_req_t q = {.handle=__atomic_exchange_n(&local[fd], 0, __ATOMIC_ACQ_REL)};
    if(q.handle)
        px_call(PX_CLOSE, &q, NULL);
}

int px_duplicate(int fd, int to) {
    if((unsigned)to >= MAX_OPEN_FILE_PER_PROC)
        return px_fail(EBADF);
    if(fd == to)
        return 0;
    px_req_t q = {.handle=px_local(fd)};
    px_forget(to);
    if(!q.handle)
        return 0;
    int handle = px_call(PX_DUP, &q, NULL);
    if(handle < 0)
        return -1;
    __atomic_store_n(&local[to], handle, __ATOMIC_RELEASE);
    return 0;
}

int px_flags(int fd, int set, int flags) {
    px_req_t q = {.handle=px_local(fd), .flags=(flags & O_NONBLOCK) ? PX_NONBLOCK : 0};
    if(px_call(set ? PX_SETATTR : PX_ATTR, &q, NULL))
        return -1;
    return set ? 0 : O_RDWR | ((q.flags & PX_NONBLOCK) ? O_NONBLOCK : 0);
}

ssize_t px_io(int fd, void* data, size_t n, int writing, unsigned flags, unsigned* actual) {
    if(n > 0x7fffffffU)
        return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd), .data=(ewokos_addr_t)data, .length=n, .flags=flags};
    int rc = px_call(writing ? PX_SEND : PX_RECV, &q, NULL);
    if(actual)
        *actual = q.size;
    return rc;
}

static int probe(ipc_source_t* s) {
    int events = 0;
    switch(s->type) {
    case IPC_SOURCE_FD:
        if(s->source.fd < 0)
            return 0;
        if(!px_local(s->source.fd)) {
            struct pollfd item = {.fd=s->source.fd, .events=s->events};
            fsinfo_t info;
            if(vfs_get_by_fd(item.fd, &info)) return POLLNVAL;
            if(vfs_poll(&item, 1, 0) < 0)
                return -1;
            return item.revents;
        }
        /* fall through */
    case IPC_SOURCE_QUEUE: {
        px_req_t q = {.handle=s->type == IPC_SOURCE_FD ? px_local(s->source.fd) : s->source.queue};
        if(s->type == IPC_SOURCE_QUEUE) q.flags = PX_QUEUE;
        int rc = px_call(PX_POLL, &q, NULL);
        if(rc < 0)
            return POLLNVAL;
        events = rc;
        break;
    }
    case IPC_SOURCE_ENDPOINT:
    case IPC_SOURCE_TICKET: {
        ipc_waitset_t set = {.count=1, .deadline=1};
        if(s->type == IPC_SOURCE_ENDPOINT)
            set.endpoints[0] = s->source.endpoint;
        else
            set.tickets[0] = s->source.ticket;
        int rc = ipc_wait_any(&set);
        if(rc != IPC_MSG_TIMEOUT)
            events = rc < 0 ? POLLNVAL : POLLIN;
        break;
    }
    case IPC_SOURCE_AIO: {
        int rc = aio_error(s->source.aio);
        if(rc != EINPROGRESS)
            events = rc < 0 ? POLLNVAL : POLLIN;
        break;
    }
    default:
        return px_fail(EINVAL);
    }
    return events & (s->events | POLLERR | POLLHUP | POLLNVAL);
}

static int wait_keys(ipc_source_t* sources, size_t count, int timeout, px_key_t* keys) {
    uint64_t end = timeout < 0 ? 0 : px_now() + (uint64_t)timeout * 1000;
    for(;;) {
        uint32_t epoch;
        if(px_epoch(&epoch))
            return -1;
        int n = 0;
        for(size_t i = 0; i < count; i++) {
            ipc_source_t* s = &sources[i];
            px_key_t key = {.events=s->events};
            switch(s->type) {
            case IPC_SOURCE_FD:
                if(s->source.fd < 0) break;
                key.id = px_local(s->source.fd);
                key.type = key.id ? PX_OBJECT : PX_NODE;
                if(!key.id) key.id = px_node(s->source.fd);
                break;
            case IPC_SOURCE_QUEUE: key.type=PX_OBJECT; key.id=s->source.queue; break;
            case IPC_SOURCE_TICKET: key.type=PX_TICKET; key.id=s->source.ticket; break;
            case IPC_SOURCE_ENDPOINT: key.type=PX_ENDPOINT; key.id=s->source.endpoint; break;
            case IPC_SOURCE_AIO: key.type=PX_AIO; key.id=(ewokos_addr_t)s->source.aio; break;
            }
            keys[i] = key;
            int events = probe(s);
            if(events < 0)
                return -1;
            sources[i].revents = events;
            n += events != 0;
        }
        uint64_t now = px_now();
        if(n || !timeout || (end && now >= end))
            return n;
        if(px_watch(epoch, end, keys, count ? count : 1))
            return -1;
    }
}

int ipc_wait_sources(ipc_source_t* sources, size_t count, int timeout) {
    if((count && !sources) || count > 1024) return px_fail(EINVAL);
    px_key_t small[8] = {0};
    px_key_t* keys = count <= 8 ? small : calloc(count, sizeof(*keys));
    if(!keys) return px_fail(ENOMEM);
    int rc = wait_keys(sources, count, timeout, keys);
    if(keys != small) free(keys);
    return rc;
}

int ipc_mq_move(int queue, ipc_mem_t handle, size_t length, unsigned priority) {
    if(!length || length > PX_MSGSIZE) return px_fail(EMSGSIZE);
    px_req_t q = {.flags=PX_QUEUE, .handle=queue, .size=handle,
                  .length=length, .priority=priority};
    int rc = px_call(PX_MOVE, &q, NULL);
    if(!rc) ipc_router_record(IPC_ROUTE_SHM, length, 0);
    return rc;
}

int ipc_mq_take(int queue, ipc_buffer_t* out, unsigned* priority) {
    if(!out) return px_fail(EINVAL);
    px_req_t q = {.flags=PX_QUEUE, .handle=queue};
    if(px_call(PX_TAKE, &q, NULL)) return -1;
    *out = (ipc_buffer_t){.handle=q.size, .addr=(void*)q.data, .size=q.length,
        .capacity=q.count, .map_refs=1, .rights=IPC_BUFFER_RW};
    if(priority) *priority = q.priority;
    ipc_router_record(IPC_ROUTE_SHM, q.length, 0);
    return 0;
}

ssize_t ipc_stream_view(int fd, const void** data) {
    if(!data) return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd)};
    int rc = px_call(PX_VIEW, &q, NULL);
    *data = rc > 0 ? (const void*)q.data : NULL;
    return rc;
}

int ipc_stream_consume(int fd, const void* data, size_t length) {
    if(length > PX_RING_MAX) return px_fail(EINVAL);
    px_req_t q = {.handle=px_local(fd), .data=(ewokos_addr_t)data, .length=length};
    int rc = px_call(PX_CONSUME, &q, NULL);
    if(!rc) ipc_router_record(IPC_ROUTE_RING, length, 0);
    return rc;
}
