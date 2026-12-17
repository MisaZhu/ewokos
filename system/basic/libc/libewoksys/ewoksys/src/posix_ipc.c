#include <ewoksys/posix_ipc.h>
#include <ewoksys/ipc_msg.h>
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

/* On contention sample the epoch BEFORE retrying the predicate. A concurrent
 * producer between that retry and sleep makes the kernel skip the park. */
int px_call(unsigned op, px_req_t* q, const struct timespec* absolute) {
    int retry = 0;
    uint32_t epoch = 0;
    for(;;) {
        if(retry && px_epoch(&epoch))
            return -1;
        int rc = syscall3(SYS_IPC_MSG, EWOK_MB_POSIX, op, (ewokos_addr_t)q);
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
        if(px_sleep(epoch, deadline))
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

static int probe(ipc_source_t* s, int* legacy) {
    int events = 0;
    switch(s->type) {
    case IPC_SOURCE_FD:
        if(s->source.fd < 0)
            return 0;
        if(!px_local(s->source.fd)) {
            struct pollfd item = {.fd=s->source.fd, .events=s->events};
            *legacy = 1;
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

int ipc_wait_sources(ipc_source_t* sources, size_t count, int timeout) {
    if((count && !sources) || count > 1024)
        return px_fail(EINVAL);
    uint64_t end = timeout < 0 ? 0 : px_now() + (uint64_t)timeout * 1000;
    for(;;) {
        uint32_t epoch;
        if(px_epoch(&epoch))
            return -1;
        int n = 0, legacy = 0;
        for(size_t i = 0; i < count; i++) {
            int events = probe(&sources[i], &legacy);
            if(events < 0)
                return -1;
            sources[i].revents = events;
            n += events != 0;
        }
        uint64_t now = px_now();
        if(n || !timeout || (end && now >= end))
            return n;
        /* Legacy VFS events have a different wake channel. Only mixed
         * waits need a periodic recheck. Pure poll still uses vfs_poll. */
        uint64_t until = end;
        if(legacy && (!until || until > now + 2000))
            until = now + 2000;
        if(px_sleep(epoch, until))
            return -1;
    }
}
