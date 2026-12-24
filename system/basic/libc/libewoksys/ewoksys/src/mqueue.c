#include <mqueue.h>
#include <ewoksys/posix_ipc.h>
#include <stdarg.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

extern mode_t ewok_umask_get(void);

static int name_copy(px_req_t* q, const char* name) {
    if(!name)
        return px_fail(EINVAL);
    size_t n = strnlen(name, PX_NAME);
    if(n == PX_NAME)
        return px_fail(ENAMETOOLONG);
    memcpy(q->name, name, n+1);
    return 0;
}

mqd_t mq_open(const char* name, int flags, ...) {
    px_req_t q = {.count=10, .size=PX_MSGSIZE};
    if(name_copy(&q, name))
        return -1;
    if(flags & ~(O_ACCMODE|O_NONBLOCK|O_CREAT|O_EXCL|O_CLOEXEC))
        return px_fail(EINVAL);
    switch(flags & O_ACCMODE) {
    case O_RDONLY: q.flags = PX_READ; break;
    case O_WRONLY: q.flags = PX_WRITE; break;
    case O_RDWR: q.flags = PX_READ | PX_WRITE; break;
    default: return px_fail(EINVAL);
    }
    if(flags & O_CREAT) {
        va_list args;
        va_start(args, flags);
        q.mode = va_arg(args, mode_t) & ~ewok_umask_get();
        const struct mq_attr* a = va_arg(args, const struct mq_attr*);
        va_end(args);
        if(a) {
            q.count = a->mq_maxmsg > 0 && a->mq_maxmsg <= PX_MAXMSG ? a->mq_maxmsg : 0;
            q.size = a->mq_msgsize > 0 && a->mq_msgsize <= PX_MSGSIZE ? a->mq_msgsize : 0;
        }
        q.flags |= PX_CREATE;
    }
    if(flags & O_EXCL)
        q.flags |= PX_EXCL;
    if(flags & O_NONBLOCK)
        q.flags |= PX_NONBLOCK;
    return px_call(PX_OPEN, &q, NULL);
}

int mq_unlink(const char* name) {
    px_req_t q = {0};
    return name_copy(&q, name) ? -1 : px_call(PX_UNLINK, &q, NULL);
}

int mq_close(mqd_t id) {
    px_req_t q = {.flags=PX_QUEUE, .handle=id};
    return px_call(PX_CLOSE, &q, NULL);
}

static int attrs(mqd_t id, const struct mq_attr* in, struct mq_attr* out) {
    px_req_t q = {.flags=PX_QUEUE, .handle=id};
    if(in && (in->mq_flags & O_NONBLOCK))
        q.flags |= PX_NONBLOCK;
    if(px_call(in ? PX_SETATTR : PX_ATTR, &q, NULL))
        return -1;
    if(out)
        *out = (struct mq_attr){(q.flags & PX_NONBLOCK) ? O_NONBLOCK : 0,
                                q.count, q.size, q.length};
    return 0;
}

int mq_getattr(mqd_t id, struct mq_attr* a) {
    return a ? attrs(id, NULL, a) : px_fail(EINVAL);
}

int mq_setattr(mqd_t id, const struct mq_attr* a, struct mq_attr* old) {
    return a ? attrs(id, a, old) : px_fail(EINVAL);
}

int mq_timedsend(mqd_t id, const char* buf, size_t n, unsigned priority,
                 const struct timespec* until) {
    if(n > PX_MSGSIZE)
        return px_fail(EMSGSIZE);
    px_req_t q = {.flags=PX_QUEUE, .handle=id, .data=(ewokos_addr_t)buf, .length=n, .priority=priority};
    return px_call(PX_SEND, &q, until);
}

int mq_send(mqd_t id, const char* buf, size_t n, unsigned priority) {
    return mq_timedsend(id, buf, n, priority, NULL);
}

ssize_t mq_timedreceive(mqd_t id, char* buf, size_t n, unsigned* priority,
                        const struct timespec* until) {
    px_req_t q = {.flags=PX_QUEUE, .handle=id, .data=(ewokos_addr_t)buf, .length=n > PX_MSGSIZE ? PX_MSGSIZE : n};
    int rc = px_call(PX_RECV, &q, until);
    if(rc >= 0 && priority)
        *priority = q.priority;
    return rc;
}

ssize_t mq_receive(mqd_t id, char* buf, size_t n, unsigned* priority) {
    return mq_timedreceive(id, buf, n, priority, NULL);
}

typedef struct {
    px_req_t q;
    struct sigevent event;
} notification_t;

static void* notify_once(void* arg) {
    notification_t* n = arg;
    if(px_call(PX_NOTIFIED, &n->q, NULL) == 0 && n->event.sigev_notify == SIGEV_THREAD)
        n->event.sigev_notify_function(n->event.sigev_value);
    free(n);
    return NULL;
}

int mq_notify(mqd_t id, const struct sigevent* event) {
    px_req_t q = {.flags=PX_QUEUE, .handle=id};
    if(!event)
        return px_call(PX_DISARM, &q, NULL);
    if(event->sigev_notify != SIGEV_NONE && event->sigev_notify != SIGEV_THREAD)
        return px_fail(ENOTSUP);
    if(event->sigev_notify == SIGEV_THREAD && !event->sigev_notify_function)
        return px_fail(EINVAL);
    notification_t* n = malloc(sizeof(*n));
    if(!n)
        return px_fail(ENOMEM);
    n->event = *event;
    if(px_call(PX_ARM, &q, NULL)) {
        free(n);
        return -1;
    }
    n->q = q;
    pthread_t t;
    if(pthread_create(&t, NULL, notify_once, n)) {
        px_call(PX_DISARM, &q, NULL);
        free(n);
        return px_fail(EAGAIN);
    }
    pthread_detach(t);
    return 0;
}
