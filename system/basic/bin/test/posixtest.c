#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_router.h>
#include <ewoksys/ipc_msg.h>
#include <aio.h>
#include <mqueue.h>
#include <ewoksys/posix_ipc.h>
#include <poll.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <sys/wait.h>

#define CHECK(e) do { if(!(e)) { printf("posixtest: FAIL %d errno=%d %s\n", __LINE__, errno, #e); return 1; } } while(0)

static int notified;
static void on_message(union sigval v) {
    __atomic_store_n(&notified, v.sival_int, __ATOMIC_RELEASE);
}

static int transport(void) {
    static char data[8192], copy[8192];
    struct mq_attr a = {.mq_maxmsg=3, .mq_msgsize=sizeof(data)};
    mqd_t q = mq_open("/transport", O_CREAT|O_EXCL|O_RDWR, 0600, &a);
    CHECK(q >= 0 && !mq_unlink("/transport"));
    ipc_route_stats_t before[IPC_ROUTE_COUNT], after[IPC_ROUTE_COUNT];
    ipc_router_stats(before);
    for(int i=0; i<12; i++) {
        memset(data, i+1, sizeof(data));
        CHECK(!mq_send(q, data, sizeof(data), 2));
        data[0] = 0;
        CHECK(!mq_send(q, "x", 1, 3));
        CHECK(mq_receive(q, copy, sizeof(copy), NULL) == 1 && copy[0] == 'x');
        CHECK(mq_receive(q, copy, sizeof(copy), NULL) == sizeof(copy));
        data[0] = i+1;
        CHECK(!memcmp(data, copy, sizeof(data)));
    }
    ipc_router_stats(after);
    CHECK(after[IPC_ROUTE_INLINE].calls >= before[IPC_ROUTE_INLINE].calls+24);
    CHECK(after[IPC_ROUTE_SHM].samples >= before[IPC_ROUTE_SHM].samples+4);
    CHECK(after[IPC_ROUTE_PROTO].samples >= before[IPC_ROUTE_PROTO].samples+4);
    printf("posixtest: adaptive copy=%u us shm=%u us\n",
           after[IPC_ROUTE_PROTO].average_us, after[IPC_ROUTE_SHM].average_us);
    ipc_buffer_t buf, taken;
    CHECK(!ipc_buffer_alloc(6001, &buf));
    memset(buf.addr, 0x5a, buf.size);
    CHECK(ipc_mq_move(q, buf.handle, buf.size-1, 4) < 0 && errno == EINVAL);
    CHECK(!ipc_buffer_info(buf.handle, &taken) && taken.addr == buf.addr);
    CHECK(!ipc_mq_move(q, buf.handle, buf.size, 4));
    CHECK(ipc_buffer_info(buf.handle, &taken) == IPC_MSG_CLOSED);
    int f[2], status;
    CHECK(!pipe(f));
    /* Hold the parent until the child has taken the message. */
    int gate[2];
    CHECK(!pipe(gate));
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        unsigned priority;
        CHECK(!ipc_mq_take(q, &taken, &priority) && priority == 4);
        CHECK(taken.size == 6001 && taken.handle != buf.handle);
        unsigned char* p = taken.addr;
        for(unsigned i=0; i<taken.capacity; i++)
            CHECK(p[i] == (i < taken.size ? 0x5a : 0));
        CHECK(!ipc_buffer_free(taken.handle));
        CHECK(write(gate[1], "g", 1) == 1);
        usleep(30000);
        exit(write(f[1], "!", 1) != 1);
    }
    CHECK(read(gate[0], copy, 1) == 1);
    close(gate[0]);
    close(gate[1]);
    ipc_source_t set[] = {
        {.type=IPC_SOURCE_FD, .source.fd=f[0], .events=POLLIN},
        {.type=IPC_SOURCE_QUEUE, .source.queue=q, .events=POLLIN}
    };
    uint64_t start = px_now();
    CHECK(ipc_wait_sources(set, 2, 5000) == 1 && set[0].revents == POLLIN);
    CHECK(px_now()-start < 4000000 && read(f[0], copy, 1) == 1 && copy[0] == '!');
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    close(f[0]);
    close(f[1]);
    CHECK(!mq_close(q));
    return 0;
}

int main(void) {
    CHECK(!transport());
    struct mq_attr a = {.mq_maxmsg=3, .mq_msgsize=16}, old;
    char buf[16];
    unsigned priority;
    const char* name = "/posixtest";
    mqd_t q = mq_open(name, O_RDWR|O_CREAT|O_EXCL, 0600, &a);
    CHECK(q >= 0);
    CHECK(mq_open(name, O_RDWR|O_CREAT|O_EXCL, 0600, &a) < 0 && errno == EEXIST);
    CHECK(mq_send(q, "a", 1, 1) == 0);
    CHECK(mq_send(q, "b", 1, 9) == 0);
    CHECK(mq_send(q, "c", 1, 9) == 0);
    a.mq_flags = O_NONBLOCK;
    CHECK(!mq_setattr(q, &a, &old) && old.mq_curmsgs == 3 && !old.mq_flags);
    CHECK(mq_send(q, "d", 1, 0) < 0 && errno == EAGAIN);
    CHECK(mq_receive(q, buf, 1, NULL) < 0 && errno == EMSGSIZE);
    CHECK(mq_receive(q, buf, 16, &priority) == 1 && *buf == 'b' && priority == 9);
    CHECK(mq_receive(q, buf, 16, NULL) == 1 && *buf == 'c');
    CHECK(mq_receive(q, buf, 16, NULL) == 1 && *buf == 'a');
    CHECK(!mq_setattr(q, &old, NULL));
    struct timespec until;
    CHECK(!clock_gettime(CLOCK_REALTIME, &until));
    until.tv_nsec += 5000000;
    if(until.tv_nsec >= 1000000000) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000;
    }
    CHECK(mq_timedreceive(q, buf, 16, NULL, &until) < 0 && errno == ETIMEDOUT);
    CHECK(!mq_unlink(name));
    CHECK(mq_open(name, O_RDONLY) < 0 && errno == ENOENT);
    mqd_t fresh = mq_open(name, O_CREAT|O_RDWR, 0600, &a);
    CHECK(fresh >= 0 && !mq_unlink(name));
    int child = fork();
    CHECK(child >= 0);
    if(!child) {
        usleep(20000);
        exit(mq_send(q, "fork", 4, 3) != 0);
    }
    ipc_source_t items[] = {
        {.type=IPC_SOURCE_QUEUE, .source.queue=fresh, .events=POLLIN},
        {.type=IPC_SOURCE_QUEUE, .source.queue=q, .events=POLLIN}
    };
    CHECK(ipc_wait_sources(items, 2, 2000) == 1 && items[1].revents == POLLIN);
    CHECK(mq_receive(q, buf, 16, NULL) == 4 && !memcmp(buf, "fork", 4));
    int status;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    struct sigevent e = {.sigev_notify=SIGEV_THREAD, .sigev_notify_function=on_message,
                         .sigev_value.sival_int=42};
    CHECK(!mq_notify(q, &e));
    CHECK(!mq_send(q, "x", 1, 0));
    for(int i=0; i<200 && !__atomic_load_n(&notified, __ATOMIC_ACQUIRE); i++)
        usleep(5000);
    CHECK(__atomic_load_n(&notified, __ATOMIC_ACQUIRE) == 42);
    CHECK(!mq_close(q));
    printf("posixtest: queues PASS\n");
    int fd = open("/route-scratch/aio", O_CREAT|O_RDWR|O_TRUNC, 0600);
    CHECK(fd >= 0);
    struct aiocb cb = {.aio_fildes=fd, .aio_buf="abcd", .aio_nbytes=4};
    CHECK(!aio_write(&cb));
    items[1] = (ipc_source_t){.type=IPC_SOURCE_AIO, .source.aio=&cb, .events=POLLIN};
    CHECK(ipc_wait_sources(items, 2, 2000) == 1 && items[1].revents == POLLIN);
    CHECK(!aio_error(&cb) && aio_return(&cb) == 4);
    CHECK(aio_return(&cb) == -1 && errno == EINVAL);
    CHECK(!aio_fsync(O_SYNC, &cb));
    const struct aiocb* wait[] = {&cb};
    CHECK(!aio_suspend(wait, 1, NULL) && aio_return(&cb) == 0);
    cb.aio_buf = buf;
    cb.aio_nbytes = 2;
    cb.aio_lio_opcode = LIO_READ;
    struct aiocb second = cb;
    second.aio_offset = 2;
    second.aio_buf = buf+2;
    struct aiocb* list[] = {&cb, &second};
    unsigned submitted = ipc_aio_ticket_count();
    CHECK(!lio_listio(LIO_WAIT, list, 2, NULL));
    CHECK(ipc_aio_ticket_count() == submitted+2);
    printf("posixtest: native tickets PASS\n");
    CHECK(aio_return(&cb) == 2 && aio_return(&second) == 2 && !memcmp(buf, "abcd", 4));
    CHECK(lseek(fd, 0, SEEK_CUR) == 0);
    CHECK(!aio_read(&cb));
    int cancel = aio_cancel(fd, &cb);
    CHECK(!aio_suspend(wait, 1, NULL));
    if(cancel == AIO_CANCELED) {
        CHECK(aio_error(&cb) == ECANCELED && aio_return(&cb) == -1);
    } else {
        CHECK((cancel == AIO_ALLDONE || cancel == AIO_NOTCANCELED) && aio_return(&cb) == 2);
    }
    ipc_endpoint_t endpoint;
    CHECK(!ipc_endpoint_create(1, &endpoint));
    items[1] = (ipc_source_t){.type=IPC_SOURCE_ENDPOINT, .source.endpoint=endpoint, .events=POLLIN};
    CHECK(ipc_wait_sources(items, 2, 5) == 0);
    CHECK(!ipc_endpoint_close(endpoint));
    CHECK(!mq_close(fresh));
    close(fd);
    printf("posixtest: PASS\n");
    return 0;
}
