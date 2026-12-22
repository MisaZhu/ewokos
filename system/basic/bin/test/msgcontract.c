/* The ready endpoint is a barrier: the server never sees a partial batch. */
#include <ewoksys/ipc_msg.h>
#include <ewoksys/kernel_tic.h>
#include <mqueue.h>
#include <ewoksys/posix_ipc.h>
#include <poll.h>
#include <errno.h>
#include <string.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#define CHECK(x) do { if(!(x)) { \
    printf("msgcontract: FAIL line %d %s\n", __LINE__, #x); return 1; \
} } while(0)

static const ewokos_addr_t high = ~(ewokos_addr_t)0 - 37;

static int caller(const char* service, const char* barrier) {
    ipc_conn_t c, ready;
    CHECK(!ipc_connect(service, &c));
    CHECK(!ipc_connect(barrier, &ready));
    ipc_ticket_t tickets[3] = {0};
    ipc_message_t msg = {0};
    for(unsigned i = 0; i < 3; i++) {
        msg.opcode = 41 + i;
        msg.args[0] = high - i;
        CHECK(!ipc_call_async(c, &msg, &tickets[i]));
    }
    ipc_ticket_t untouched = 123;
    CHECK(ipc_call_async(c, &msg, &untouched) == IPC_MSG_AGAIN && untouched == 123);
    CHECK(!ipc_cancel(tickets[1]));
    ewokos_addr_t value = 99;
    CHECK(ipc_try_wait(tickets[1], &value) == IPC_MSG_CLOSED && value == 99);
    CHECK(!ipc_try_send(c, 44, high, 0, 0, 0));
    CHECK(!ipc_try_send(ready, 1, 0, 0, 0, 0));

    uint64_t now;
    CHECK(!kernel_tic(NULL, &now));
    /* Collect in reverse order, even after the first reply is committed. */
    CHECK(!ipc_wait(tickets[2], &value, now + 3000000) && value == high - 2);
    CHECK(ipc_try_wait(tickets[2], &value) == IPC_MSG_CLOSED);
    CHECK(ipc_cancel(tickets[0]) == IPC_MSG_BUSY);
    CHECK(!ipc_try_wait(tickets[0], &value) && value == high);
    CHECK(ipc_try_wait(tickets[0], &value) == IPC_MSG_CLOSED);
    CHECK(!ipc_try_send(ready, 2, high, 0, 0, 0));
    printf("msgcontract: caller verified\n");
    return 0;
}

/* A name can be reused while a full queue is still open. A third
 * descriptor opened by name must address only the new generation. */
static int queue_generations(void) {
    char name[IPC_NAME_MAX], buf[8];
    snprintf(name, sizeof(name), "/msggen.%d", getpid());
    const int create = O_CREAT | O_EXCL | O_RDWR | O_NONBLOCK;
    struct mq_attr attr = {.mq_maxmsg=1, .mq_msgsize=sizeof(buf)};
    mqd_t old = mq_open(name, create, 0600, &attr);
    CHECK(old >= 0 && !mq_unlink(name));
    CHECK(!mq_send(old, "old", 3, 2));
    mqd_t fresh = mq_open(name, create, 0600, &attr);
    CHECK(fresh >= 0);
    mqd_t writer = mq_open(name, O_WRONLY | O_NONBLOCK);
    CHECK(!mq_unlink(name));
    CHECK(writer >= 0 && old != fresh && writer != fresh && writer != old);
    ipc_source_t sources[] = {
        {.type=IPC_SOURCE_QUEUE, .source.queue=old, .events=POLLIN | POLLOUT},
        {.type=IPC_SOURCE_QUEUE, .source.queue=fresh, .events=POLLIN | POLLOUT}
    };
    CHECK(ipc_wait_sources(sources, 2, 0) == 2);
    CHECK(sources[0].revents == POLLIN && sources[1].revents == POLLOUT);
    CHECK(mq_receive(fresh, buf, sizeof(buf), NULL) == -1 && errno == EAGAIN);
    CHECK(!mq_send(writer, "new", 3, 7));
    CHECK(!mq_close(writer));
    unsigned priority = 0;
    CHECK(mq_receive(old, buf, sizeof(buf), &priority) == 3);
    CHECK(priority == 2 && !memcmp(buf, "old", 3));
    CHECK(ipc_wait_sources(sources, 2, 0) == 2);
    CHECK(sources[0].revents == POLLOUT && sources[1].revents == POLLIN);
    CHECK(!mq_close(old));
    CHECK(ipc_wait_sources(sources, 2, 0) == 2);
    CHECK(sources[0].revents == POLLNVAL && sources[1].revents == POLLIN);
    CHECK(mq_receive(fresh, buf, sizeof(buf), &priority) == 3);
    CHECK(priority == 7 && !memcmp(buf, "new", 3));
    sources[1].events = POLLIN;
    CHECK(!ipc_wait_sources(&sources[1], 1, 0) && !sources[1].revents);
    CHECK(!mq_close(fresh));
    printf("msgcontract: queue generations verified\n");
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    char service[IPC_NAME_MAX], barrier[IPC_NAME_MAX];
    snprintf(service, sizeof(service), "contract.%d", getpid());
    snprintf(barrier, sizeof(barrier), "ready.%d", getpid());
    ipc_endpoint_t ep, ready;
    CHECK(!ipc_endpoint_create(3, &ep) && !ipc_publish(ep, service));
    CHECK(!ipc_endpoint_create(1, &ready) && !ipc_publish(ready, barrier));
    int child = fork();
    CHECK(child >= 0);
    if(!child) exit(caller(service, barrier));
    uint64_t now;
    CHECK(!kernel_tic(NULL, &now));
    ipc_waitset_t set = {.count=1, .endpoints={ready}, .deadline=now + 3000000};
    CHECK(ipc_wait_any(&set) == 0);
    ipc_envelope_t first, next = {0};
    CHECK(!ipc_try_receive(ready, &first) && first.sender_pid == child);
    CHECK(first.msg.opcode == 1);
    ipc_endpoint_t stale;
    CHECK(!ipc_endpoint_create(1, &stale));
    CHECK(!ipc_endpoint_close(stale));
    CHECK(!ipc_try_receive(ep, &first) && first.sender_pid == child);
    CHECK(first.reply && first.msg.opcode == 41 && first.msg.args[0] == high);
    ewokos_addr_t value = 123;
    CHECK(ipc_try_wait(first.reply, &value) == IPC_MSG_DENIED && value == 123);
    /* Failed reservation must not consume the reply or dequeue the next call. */
    CHECK(ipc_reply_receive(stale, first.reply, 0, &next) == IPC_MSG_CLOSED);
    CHECK(!ipc_reply_receive(ep, first.reply, high, &next));
    CHECK(next.reply && next.reply != first.reply && next.sender_pid == child);
    CHECK(next.msg.opcode == 43 && next.msg.args[0] == high - 2);
    CHECK(ipc_reply_scalar(first.reply, 0) == IPC_MSG_CLOSED);
    CHECK(!ipc_reply_scalar(next.reply, high - 2));
    CHECK(!ipc_try_receive(ep, &next) && !next.reply && next.msg.opcode == 44);
    CHECK(next.msg.args[0] == high && ipc_try_receive(ep, &next) == IPC_MSG_AGAIN);
    CHECK(!ipc_endpoint_close(ep));
    /* Independently verify child completion before trusting waitpid. */
    CHECK(!kernel_tic(NULL, &now));
    set.deadline = now + 3000000;
    CHECK(ipc_wait_any(&set) == 0);
    CHECK(!ipc_try_receive(ready, &next) && next.sender_pid == child);
    CHECK(next.msg.opcode == 2 && next.msg.args[0] == high);
    CHECK(!ipc_endpoint_close(ready));
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    CHECK(!queue_generations());
    printf("msgcontract: PASS\n");
    return 0;
}
