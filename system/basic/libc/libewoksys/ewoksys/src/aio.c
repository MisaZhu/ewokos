#include <aio.h>
#include <ewoksys/posix_ipc.h>
#include <errno.h>
#include <fcntl.h>
#include <unistd.h>
#include <string.h>
#include <stdlib.h>

#define JOBS 32
enum { QUEUED, RUNNING, DONE, FLUSH };
typedef struct {
    struct aiocb* cb;
    unsigned state, op;
    int error;
    ssize_t result;
    uint64_t sequence;
} job_t;
static job_t jobs[JOBS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t sequence;
static int active;

void px_aio_child(void) {
    lock = PTHREAD_MUTEX_INITIALIZER;
    memset(jobs, 0, sizeof(jobs));
    active = 0;
}

static job_t* find_job(const struct aiocb* cb) {
    for(int i=0; i<JOBS; i++)
        if(jobs[i].cb == cb)
            return &jobs[i];
    return NULL;
}

static void* callback(void* arg) {
    struct sigevent event = *(struct sigevent*)arg;
    free(arg);
    event.sigev_notify_function(event.sigev_value);
    return NULL;
}

static void notify(struct sigevent event) {
    px_req_t q = {0};
    px_call(PX_PULSE, &q, NULL);
    if(event.sigev_notify == SIGEV_THREAD) {
        struct sigevent* copy = malloc(sizeof(*copy));
        pthread_t t;
        if(copy) {
            *copy = event;
            if(!pthread_create(&t, NULL, callback, copy)) {
                pthread_detach(t);
                return;
            }
            free(copy);
        }
        event.sigev_notify_function(event.sigev_value);
    }
}

static void* worker(void* unused) {
    (void)unused;
    for(;;) {
        pthread_mutex_lock(&lock);
        job_t* j = NULL;
        for(int i=0; i<JOBS; i++)
            if(jobs[i].cb && jobs[i].state == QUEUED && (!j || jobs[i].sequence < j->sequence))
                j = &jobs[i];
        if(!j) {
            active = 0;
            pthread_mutex_unlock(&lock);
            return NULL;
        }
        j->state = RUNNING;
        struct aiocb* cb = j->cb;
        pthread_mutex_unlock(&lock);
        ssize_t result;
        if(j->op == FLUSH)
            result = fsync(cb->aio_fildes);
        else if(j->op == LIO_READ)
            result = pread(cb->aio_fildes, (void*)cb->aio_buf, cb->aio_nbytes, cb->aio_offset);
        else
            result = pwrite(cb->aio_fildes, (const void*)cb->aio_buf, cb->aio_nbytes, cb->aio_offset);
        int error = result < 0 ? errno : 0;
        struct sigevent event = cb->aio_sigevent;
        pthread_mutex_lock(&lock);
        j->result = result;
        j->error = error;
        j->state = DONE;
        pthread_mutex_unlock(&lock);
        notify(event);
    }
}

static int submit(struct aiocb* cb, int op) {
    if(!cb || cb->aio_reqprio || (op != FLUSH && (cb->aio_offset < 0 ||
            cb->aio_nbytes > 0x7fffffffU || (cb->aio_nbytes && !cb->aio_buf))))
        return px_fail(EINVAL);
    if(cb->aio_fildes < 0)
        return px_fail(EBADF);
    if(cb->aio_sigevent.sigev_notify != SIGEV_NONE &&
            (cb->aio_sigevent.sigev_notify != SIGEV_THREAD || !cb->aio_sigevent.sigev_notify_function))
        return px_fail(ENOTSUP);
    pthread_mutex_lock(&lock);
    int error = 0;
    job_t* j = find_job(NULL);
    if(find_job(cb))
        error = EINVAL;
    else if(!j)
        error = EAGAIN;
    else {
        *j = (job_t){cb, QUEUED, op, EINPROGRESS, -1, ++sequence};
        if(!active) {
            pthread_t t;
            if(pthread_create(&t, NULL, worker, NULL)) {
                j->cb = NULL;
                error = EAGAIN;
            } else {
                active = 1;
                pthread_detach(t);
            }
        }
    }
    pthread_mutex_unlock(&lock);
    return error ? px_fail(error) : 0;
}

int aio_read(struct aiocb* cb) { return submit(cb, LIO_READ); }
int aio_write(struct aiocb* cb) { return submit(cb, LIO_WRITE); }
int aio_fsync(int op, struct aiocb* cb) {
    return op == O_SYNC || op == O_DSYNC ? submit(cb, FLUSH) : px_fail(EINVAL);
}

int aio_error(const struct aiocb* cb) {
    pthread_mutex_lock(&lock);
    job_t* j = cb ? find_job(cb) : NULL;
    int error = j ? j->error : -1;
    pthread_mutex_unlock(&lock);
    return error < 0 ? px_fail(EINVAL) : error;
}

ssize_t aio_return(struct aiocb* cb) {
    pthread_mutex_lock(&lock);
    job_t* j = cb ? find_job(cb) : NULL;
    int error = !j || j->state != DONE ? EINVAL : j->error;
    ssize_t result = -1;
    if(j && j->state == DONE) {
        result = j->result;
        j->cb = NULL;
    }
    pthread_mutex_unlock(&lock);
    return error ? px_fail(error) : result;
}

int aio_cancel(int fd, struct aiocb* cb) {
    if(fd < 0)
        return px_fail(EBADF);
    struct sigevent events[JOBS];
    int count = 0, running = 0;
    pthread_mutex_lock(&lock);
    for(int i=0; i<JOBS; i++) {
        job_t* j = &jobs[i];
        if(!j->cb || (cb && j->cb != cb) || j->cb->aio_fildes != fd)
            continue;
        if(j->state == RUNNING)
            running = 1;
        if(j->state == QUEUED) {
            j->state = DONE;
            j->error = ECANCELED;
            events[count++] = j->cb->aio_sigevent;
        }
    }
    pthread_mutex_unlock(&lock);
    for(int i=0; i<count; i++)
        notify(events[i]);
    return running ? AIO_NOTCANCELED : count ? AIO_CANCELED : AIO_ALLDONE;
}

int aio_suspend(const struct aiocb* const list[], int n, const struct timespec* timeout) {
    if(!list || n <= 0 || (timeout && (timeout->tv_sec < 0 || timeout->tv_nsec < 0 ||
            timeout->tv_nsec >= 1000000000L)))
        return px_fail(EINVAL);
    uint64_t end = timeout ? px_now() + (uint64_t)timeout->tv_sec*1000000 +
        (timeout->tv_nsec+999)/1000 : 0;
    for(;;) {
        uint32_t epoch;
        if(px_epoch(&epoch))
            return -1;
        int valid = 0;
        for(int i=0; i<n; i++) {
            if(!list[i]) continue;
            int e = aio_error(list[i]);
            if(e < 0) return -1;
            if(e != EINPROGRESS) return 0;
            valid++;
        }
        if(!valid) return px_fail(EINVAL);
        if(timeout && px_now() >= end) return px_fail(EAGAIN);
        if(px_sleep(epoch, end)) return -1;
    }
}

int lio_listio(int mode, struct aiocb* const list[], int n, struct sigevent* event) {
    if(!list || n < 0 || n > JOBS || (mode != LIO_WAIT && mode != LIO_NOWAIT))
        return px_fail(EINVAL);
    if(mode == LIO_NOWAIT && event && event->sigev_notify != SIGEV_NONE)
        return px_fail(ENOTSUP);
    int error = 0;
    const struct aiocb* pending[JOBS];
    int count = 0;
    for(int i=0; i<n; i++) {
        struct aiocb* cb = list[i];
        if(!cb || cb->aio_lio_opcode == LIO_NOP) continue;
        if(cb->aio_lio_opcode != LIO_READ && cb->aio_lio_opcode != LIO_WRITE)
            error = EINVAL;
        else if(submit(cb, cb->aio_lio_opcode))
            error = errno;
        else
            pending[count++] = cb;
    }
    if(mode == LIO_WAIT)
        for(int i=0; i<count; i++)
            if(aio_suspend(&pending[i], 1, NULL) || aio_error(pending[i]))
                error = EIO;
    return error ? px_fail(error) : 0;
}
