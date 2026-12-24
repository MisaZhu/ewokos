#include <ewoksys/ipc_msg.h>
#include <ewoksys/kernel_tic.h>
#include <unistd.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>

#define CHECK(expr) do { if(!(expr)) { \
    printf("msgtest: FAIL line %d: %s\n", __LINE__, #expr); return 1; \
} } while(0)

static int client(const char* name, ipc_endpoint_t foreign) {
    ipc_conn_t conn;
    ipc_envelope_t env;
    CHECK(ipc_endpoint_close(foreign) == IPC_MSG_CLOSED);
    CHECK(ipc_try_receive(foreign, &env) == IPC_MSG_CLOSED);
    CHECK(ipc_connect(name, &conn) == 0);
    for(unsigned i = 0; i < 128; i++)
        CHECK(ipc_send_scalar(conn, i, i, 2, 3, 4) == 0);
    ewokos_addr_t result;
    CHECK(ipc_call_scalar(conn, 128, 1, 2, 3, 4, &result) == 0);
    CHECK(result == ~(ewokos_addr_t)0);
    CHECK(ipc_call_scalar(conn, 129, 0, 0, 0, 0, &result) == IPC_MSG_CLOSED);
    CHECK(ipc_try_send(conn, 0, 0, 0, 0, 0) == IPC_MSG_CLOSED);
    return 0;
}

/* Exit with the endpoint still published. The first case drops a live
 * request, the second must preserve a committed but uncollected reply. */
static int server_exit(const char* name, int reply) {
    int child = fork();
    CHECK(child >= 0);
    if(child == 0) {
        ipc_endpoint_t ep;
        ipc_envelope_t env;
        CHECK(ipc_endpoint_create(1, &ep) == 0);
        CHECK(ipc_publish(ep, name) == 0);
        CHECK(ipc_receive(ep, &env) == 0 && env.reply);
        if(reply)
            CHECK(ipc_reply_scalar(env.reply, 42) == 0);
        exit(0);
    }

    ipc_conn_t conn;
    int rc = IPC_MSG_CLOSED;
    for(int i = 0; i < 500 && rc == IPC_MSG_CLOSED; i++) {
        usleep(10000);
        rc = ipc_connect(name, &conn);
    }
    CHECK(rc == 0);
    ewokos_addr_t result = 0;
    rc = ipc_call_scalar(conn, 1, 0, 0, 0, 0, &result);
    CHECK(reply ? (rc == 0 && result == 42) : rc == IPC_MSG_CLOSED);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(ipc_try_send(conn, 0, 0, 0, 0, 0) == IPC_MSG_CLOSED);
    return 0;
}

/* The control and ack mailboxes are barriers. Neither queue pressure nor
 * delivery-before-cancellation depends on which CPU happens to run first. */
static int async_client(const char* name, const char* control, const char* ack) {
    ipc_conn_t c, go;
    ipc_endpoint_t ready;
    ipc_envelope_t env;
    ipc_message_t msg = {0};
    ipc_ticket_t tickets[IPC_TICKET_MAX], extra = 0;
    ewokos_addr_t value = 7;
    uint64_t now;
    CHECK(ipc_connect(name, &c) == 0);
    CHECK(ipc_connect(control, &go) == 0);
    CHECK(ipc_endpoint_create(1, &ready) == 0);
    CHECK(ipc_publish(ready, ack) == 0);

    for(unsigned i = 0; i < IPC_TICKET_MAX; i++) {
        msg.opcode = i;
        CHECK(ipc_call_async(c, &msg, &tickets[i]) == 0);
    }
    CHECK(ipc_call_async(c, &msg, &extra) == IPC_MSG_LIMIT && !extra);
    CHECK(ipc_try_wait(tickets[0], &value) == IPC_MSG_AGAIN && value == 7);
    CHECK(ipc_cancel(tickets[2]) == 0);
    CHECK(ipc_cancel(tickets[2]) == IPC_MSG_CLOSED);
    CHECK(ipc_send_scalar(c, 50, 0, 0, 0, 0) == 0);
    CHECK(ipc_call_async(c, &msg, &extra) == IPC_MSG_AGAIN && !extra);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_call_until(c, &msg, now + 20000, &value) == IPC_MSG_TIMEOUT);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_wait(tickets[3], &value, now + 20000) == IPC_MSG_TIMEOUT);
    CHECK(ipc_try_wait(tickets[3], &value) == IPC_MSG_CLOSED);

    /* Expiry without waiting must release a full queue slot. */
    msg.opcode = 51;
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_call_async_until(c, &msg, now + 20000, &extra) == 0);
    CHECK(ipc_send_scalar(c, 52, 0, 0, 0, 0) == 0);
    CHECK(ipc_try_wait(extra, &value) == IPC_MSG_TIMEOUT);
    CHECK(ipc_send_scalar(go, 1, 0, 0, 0, 0) == 0);
    CHECK(ipc_wait(tickets[0], &value, 0) == 0 && value == 100);
    CHECK(ipc_cancel(tickets[1]) == IPC_MSG_BUSY);
    for(unsigned i = 1; i < IPC_TICKET_MAX; i++) {
        if(i == 2 || i == 3)
            continue;
        CHECK(ipc_try_wait(tickets[i], &value) == 0 && value == i + 100);
    }

    for(unsigned i = 0; i < 2; i++) {
        msg.opcode = 60 + i;
        CHECK(ipc_call_async(c, &msg, &extra) == 0);
        CHECK(ipc_receive(ready, &env) == 0 && env.msg.opcode == i);
        if(i == 0)
            CHECK(ipc_cancel(extra) == IPC_MSG_DELIVERED);
        else {
            CHECK(kernel_tic(NULL, &now) == 0);
            CHECK(ipc_wait(extra, &value, now + 20000) == IPC_MSG_TIMEOUT);
        }
        CHECK(ipc_send_scalar(go, 2, 0, 0, 0, 0) == 0);
    }

    msg.opcode = 70;
    CHECK(ipc_call_async(c, &msg, &extra) == 0);
    CHECK(ipc_send_scalar(c, 71, 0, 0, 0, 0) == 0);
    CHECK(ipc_send_scalar(go, 3, 0, 0, 0, 0) == 0);
    CHECK(ipc_wait(extra, &value, 0) == 0 && value == 777);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_call_until(c, &msg, now + 2000000, &value) == 0 && value == 888);
    return 0;
}

static int transactions(const char* name) {
    char control[IPC_NAME_MAX], ack[IPC_NAME_MAX];
    snprintf(control, sizeof(control), "control.%d", getpid());
    snprintf(ack, sizeof(ack), "ack.%d", getpid());
    ipc_endpoint_t ep, gate;
    ipc_conn_t notify;
    ipc_envelope_t env;
    ipc_reply_t replies[IPC_TICKET_MAX] = {0};
    CHECK(ipc_endpoint_create(IPC_TICKET_MAX, &ep) == 0);
    CHECK(ipc_publish(ep, name) == 0);
    CHECK(ipc_endpoint_create(2, &gate) == 0);
    CHECK(ipc_publish(gate, control) == 0);
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        exit(async_client(name, control, ack));

    CHECK(ipc_receive(gate, &env) == 0 && env.msg.opcode == 1);
    CHECK(ipc_connect(ack, &notify) == 0);
    for(unsigned i = 0; i < IPC_TICKET_MAX; i++) {
        if(i == 2 || i == 3)
            continue;
        CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == i);
        CHECK(ipc_cancel(env.reply) == IPC_MSG_DENIED);
        replies[i] = env.reply;
    }
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 50);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 52);
    for(int i = IPC_TICKET_MAX - 1; i > 0; i--)
        if(replies[i])
            CHECK(ipc_reply_scalar(replies[i], i + 100) == 0);
    /* Empty queue: block after committing exactly one reply. */
    CHECK(ipc_reply_receive(ep, replies[0], 100, &env) == 0);
    for(unsigned i = 0; i < 2; i++) {
        if(i)
            CHECK(ipc_receive(ep, &env) == 0);
        CHECK(env.msg.opcode == 60 + i);
        CHECK(ipc_send_scalar(notify, i, 0, 0, 0, 0) == 0);
        ipc_envelope_t signal;
        CHECK(ipc_receive(gate, &signal) == 0 && signal.msg.opcode == 2);
        CHECK(ipc_reply_scalar(env.reply, 99) == IPC_MSG_CLOSED);
    }
    CHECK(ipc_receive(gate, &env) == 0 && env.msg.opcode == 3);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 70);
    CHECK(ipc_reply_receive(0, env.reply, 1, &env) == IPC_MSG_CLOSED);
    CHECK(ipc_reply_receive(ep, env.reply, 777, &env) == 0 && env.msg.opcode == 71);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 70);
    CHECK(ipc_reply_scalar(env.reply, 888) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(ipc_endpoint_close(ep) == 0);
    CHECK(ipc_endpoint_close(gate) == 0);
    printf("msgtest: transactions PASS\n");
    return 0;
}

/* Model a VFS dispatcher contacting two drivers from one thread. A stalled
 * driver must not monopolize the reply slot or delay an independent one. */
static int concurrent_client(const char* slow_name, const char* fast_name) {
    ipc_conn_t slow, fast;
    ipc_ticket_t pending, ready, queued;
    ipc_message_t msg = {.opcode = 90};
    ewokos_addr_t value = 0;
    uint64_t now;
    CHECK(ipc_connect(slow_name, &slow) == 0);
    CHECK(ipc_connect(fast_name, &fast) == 0);
    CHECK(kernel_tic(NULL, &now) == 0);
    CHECK(ipc_call_async_until(slow, &msg, now, &pending) == IPC_MSG_TIMEOUT);
    CHECK(ipc_call_async(slow, &msg, &pending) == 0);
    msg.opcode++;
    CHECK(ipc_call_async(slow, &msg, &queued) == 0);
    CHECK(ipc_call_async(fast, &msg, &ready) == 0);
    CHECK(ipc_wait(ready, &value, now + 2000000) == 0 && value == 123);
    CHECK(ipc_try_wait(pending, &value) == IPC_MSG_AGAIN);
    CHECK(ipc_send_scalar(fast, 92, 0, 0, 0, 0) == 0);
    CHECK(ipc_wait(pending, &value, 0) == IPC_MSG_CLOSED);
    CHECK(ipc_wait(queued, &value, 0) == IPC_MSG_CLOSED);
    CHECK(ipc_try_send(slow, 1, 0, 0, 0, 0) == IPC_MSG_CLOSED);
    CHECK(ipc_call_scalar(fast, 93, 0, 0, 0, 0, &value) == 0 && value == 456);
    return 0;
}

static int concurrent_endpoints(const char* name) {
    char fast_name[IPC_NAME_MAX];
    snprintf(fast_name, sizeof(fast_name), "fast.%d", getpid());
    ipc_endpoint_t slow, fast;
    ipc_envelope_t env;
    CHECK(ipc_endpoint_create(2, &slow) == 0);
    CHECK(ipc_endpoint_create(1, &fast) == 0);
    CHECK(ipc_publish(slow, name) == 0);
    CHECK(ipc_publish(fast, fast_name) == 0);
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        exit(concurrent_client(name, fast_name));
    CHECK(ipc_receive(slow, &env) == 0 && env.msg.opcode == 90);
    ipc_reply_t stale = env.reply;
    CHECK(ipc_receive(fast, &env) == 0 && env.msg.opcode == 91);
    CHECK(ipc_reply_receive(fast, env.reply, 123, &env) == 0 && env.msg.opcode == 92);
    CHECK(ipc_endpoint_close(slow) == 0);
    CHECK(ipc_reply_scalar(stale, 0) == IPC_MSG_CLOSED);
    CHECK(ipc_receive(fast, &env) == 0 && env.msg.opcode == 93);
    CHECK(ipc_reply_scalar(env.reply, 456) == 0);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(ipc_endpoint_close(fast) == 0);
    printf("msgtest: independent endpoints PASS\n");
    return 0;
}

enum { CLIENTS = 4, RPC_ROUNDS = 128 };

/* Separate server processes allow the two endpoints to make progress on
 * different CPUs. Validate each sender's FIFO order even under contention. */
static int rpc_server(const char* name, const char* control, unsigned id, unsigned servers) {
    ipc_endpoint_t ep;
    ipc_conn_t gate;
    ipc_envelope_t env;
    unsigned next[CLIENTS] = {0};
    int pid[CLIENTS] = {0};
    CHECK(!ipc_endpoint_create(CLIENTS, &ep) && !ipc_publish(ep, name));
    CHECK(!ipc_connect(control, &gate));
    CHECK(!ipc_send_scalar(gate, 1, id, 0, 0, 0));
    CHECK(!ipc_receive(ep, &env));
    unsigned total = CLIENTS / servers * RPC_ROUNDS;
    for(unsigned n = 0; n < total; n++) {
        unsigned client_id = env.msg.opcode;
        CHECK(env.reply && env.msg.type == IPC_MSG_CALL);
        CHECK(client_id < CLIENTS && client_id % servers == id);
        unsigned seq = next[client_id]++;
        CHECK(seq < RPC_ROUNDS && env.msg.args[0] == seq);
        if(!seq) pid[client_id] = env.sender_pid;
        CHECK(env.sender_pid == pid[client_id] && env.msg.args[1] == (unsigned)env.sender_pid);
        ewokos_addr_t value = ~(ewokos_addr_t)(client_id * RPC_ROUNDS + seq);
        if(n + 1 == total) CHECK(!ipc_reply_scalar(env.reply, value));
        else CHECK(!ipc_reply_receive(ep, env.reply, value, &env));
    }
    CHECK(ipc_try_receive(ep, &env) == IPC_MSG_AGAIN);
    CHECK(!ipc_endpoint_close(ep));
    return 0;
}

static int rpc_client(const char* name, const char* control, unsigned id) {
    ipc_conn_t c, gate;
    ewokos_addr_t value;
    unsigned pid = getpid();
    CHECK(!ipc_connect(name, &c) && !ipc_connect(control, &gate));
    CHECK(!ipc_call_scalar(gate, 2, id, 0, 0, 0, &value) && value == id);
    for(unsigned seq = 0; seq < RPC_ROUNDS; seq++) {
        CHECK(!ipc_fast_call(c, id, seq, pid, 0, 0, &value));
        CHECK(value == ~(ewokos_addr_t)(id * RPC_ROUNDS + seq));
    }
    CHECK(!ipc_send_scalar(gate, 3, id, 0, 0, 0));
    return 0;
}

static int rpc_load(const char* control, unsigned servers) {
    char names[2][IPC_NAME_MAX];
    int workers[2 + CLIENTS];
    ipc_reply_t start[CLIENTS] = {0};
    ipc_endpoint_t gate;
    ipc_envelope_t env;
    CHECK(!ipc_endpoint_create(CLIENTS, &gate) && !ipc_publish(gate, control));
    for(unsigned i = 0; i < servers; i++) {
        snprintf(names[i], sizeof(names[i]), "rpc.%d.%u", getpid(), i);
        workers[i] = fork();
        CHECK(workers[i] >= 0);
        if(!workers[i]) exit(rpc_server(names[i], control, i, servers));
        CHECK(!ipc_receive(gate, &env) && env.msg.opcode == 1 && env.msg.args[0] == i);
    }
    for(unsigned i = 0; i < CLIENTS; i++) {
        workers[servers+i] = fork();
        CHECK(workers[servers+i] >= 0);
        if(!workers[servers+i]) exit(rpc_client(names[i % servers], control, i));
    }
    /* Do not time fork or name resolution. All clients must be waiting. */
    for(unsigned i = 0; i < CLIENTS; i++) {
        CHECK(!ipc_receive(gate, &env) && env.msg.opcode == 2 && env.reply);
        unsigned id = env.msg.args[0];
        CHECK(id < CLIENTS && !start[id] && env.sender_pid == workers[servers+id]);
        start[id] = env.reply;
    }
    uint64_t begin, end;
    /* HVF can complete the batch between two kernel_usec publications. */
    CHECK(!kernel_tic_nsec(&begin));
    for(unsigned i = 0; i < CLIENTS; i++)
        CHECK(!ipc_reply_scalar(start[i], i));
    for(unsigned i = 0; i < CLIENTS; i++)
        CHECK(!ipc_receive(gate, &env) && env.msg.opcode == 3);
    CHECK(!kernel_tic_nsec(&end) && end > begin);
    for(unsigned i = 0; i < servers + CLIENTS; i++) {
        int status = -1;
        CHECK(waitpid(workers[i], &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
    }
    CHECK(!ipc_endpoint_close(gate));
    unsigned calls = CLIENTS * RPC_ROUNDS;
    printf("msgtest: rpc endpoints=%u clients=%u calls=%u elapsed_us=%u calls_per_s=%u PASS\n",
           servers, CLIENTS, calls, (unsigned)((end-begin)/1000), (unsigned)(calls*1000000000ULL/(end-begin)));
    return 0;
}

/* Race cancellation against close with one delivered and the rest queued.
 * Reuse the same caller and exhaust its ticket quota every round so a leaked
 * slot fails the next submission. Finally exit with all tickets outstanding. */
enum { CLOSE_ROUNDS = 8 };

static int closing_client(const char* name, const char* control) {
    ipc_conn_t gate, c;
    ipc_message_t msg = {0};
    ipc_ticket_t tickets[IPC_TICKET_MAX];
    ewokos_addr_t value;
    CHECK(!ipc_connect(control, &gate));
    for(unsigned round = 0; round <= CLOSE_ROUNDS; round++) {
        CHECK(!ipc_call_scalar(gate, 1, round, 0, 0, 0, &value));
        CHECK(!ipc_connect(name, &c));
        for(unsigned i = 0; i < IPC_TICKET_MAX - 1; i++)
            CHECK(!ipc_call_async(c, &msg, &tickets[i]));
        CHECK(!ipc_call_scalar(gate, 2, round, 0, 0, 0, &value));
        if(round == CLOSE_ROUNDS) return 0;
        for(unsigned i = 0; i < IPC_TICKET_MAX - 1; i++) {
            int rc = ipc_cancel(tickets[i]);
            CHECK(rc == IPC_MSG_CLOSED || rc == (i ? 0 : IPC_MSG_DELIVERED));
            CHECK(ipc_try_wait(tickets[i], &value) == IPC_MSG_CLOSED);
        }
    }
    return 1;
}

static int close_race(const char* control) {
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "close.%d", getpid());
    ipc_endpoint_t gate, ep;
    ipc_envelope_t env, request;
    CHECK(!ipc_endpoint_create(1, &gate) && !ipc_publish(gate, control));
    int child = fork();
    CHECK(child >= 0);
    if(!child) exit(closing_client(name, control));
    for(unsigned round = 0; round <= CLOSE_ROUNDS; round++) {
        CHECK(!ipc_receive(gate, &env) && env.msg.opcode == 1 && env.msg.args[0] == round);
        CHECK(!ipc_endpoint_create(IPC_TICKET_MAX, &ep) && !ipc_publish(ep, name));
        CHECK(!ipc_reply_scalar(env.reply, 0));
        CHECK(!ipc_receive(gate, &env) && env.msg.opcode == 2 && env.msg.args[0] == round);
        CHECK(!ipc_receive(ep, &request) && request.reply);
        CHECK(!ipc_reply_scalar(env.reply, 0));
        if(round == CLOSE_ROUNDS) {
            int status = -1;
            CHECK(waitpid(child, &status, 0) >= 0 && WIFEXITED(status) && !WEXITSTATUS(status));
            CHECK(ipc_try_receive(ep, &env) == IPC_MSG_AGAIN);
            CHECK(ipc_reply_scalar(request.reply, 0) == IPC_MSG_CLOSED);
        }
        CHECK(!ipc_endpoint_close(ep));
        CHECK(ipc_reply_scalar(request.reply, 0) == IPC_MSG_CLOSED);
    }
    CHECK(!ipc_endpoint_close(gate));
    printf("msgtest: close cancel exit PASS\n");
    return 0;
}

int main(void) {
    setbuf(stdout, NULL);
    char name[IPC_NAME_MAX];
    snprintf(name, sizeof(name), "msgtest.%d", getpid());
    ipc_endpoint_t ep;
    ipc_conn_t conn;
    ipc_envelope_t env;
    CHECK(ipc_endpoint_create(0, &ep) == IPC_MSG_INVALID);
    CHECK(ipc_endpoint_create(2, &ep) == 0);
    CHECK(ipc_publish(ep, name) == 0);
    CHECK(ipc_publish(ep, name) == IPC_MSG_BUSY);
    CHECK(ipc_connect(name, &conn) == 0);
    CHECK(ipc_try_receive(ep, &env) == IPC_MSG_AGAIN);
    CHECK(ipc_try_send(conn, 1, 0, 0, 0, 0) == 0);
    CHECK(ipc_try_send(conn, 2, 0, 0, 0, 0) == 0);
    CHECK(ipc_try_send(conn, 3, 0, 0, 0, 0) == IPC_MSG_AGAIN);
    CHECK(ipc_try_receive(ep, &env) == 0 && env.msg.opcode == 1);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 2);
    CHECK(ipc_disconnect(conn) == 0);
    CHECK(ipc_try_send(conn, 1, 0, 0, 0, 0) == IPC_MSG_CLOSED);
    int child = fork();
    CHECK(child >= 0);
    if(!child)
        return client(name, ep);

    for(unsigned i = 0; i < 128; i++) {
        CHECK(ipc_receive(ep, &env) == 0);
        CHECK(env.sender_pid == child && env.msg.type == IPC_MSG_SCALAR && !env.reply);
        CHECK(env.msg.opcode == i && env.msg.args[0] == i && env.msg.args[3] == 4);
    }
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 128);
    CHECK(env.msg.type == IPC_MSG_CALL && env.reply);
    CHECK(ipc_reply_scalar(env.reply, ~(ewokos_addr_t)0) == 0);
    CHECK(ipc_reply_scalar(env.reply, 0) < 0);
    CHECK(ipc_receive(ep, &env) == 0 && env.msg.opcode == 129);
    CHECK(ipc_endpoint_close(ep) == 0);
    CHECK(ipc_connect(name, &conn) == IPC_MSG_CLOSED);
    int status = -1;
    CHECK(waitpid(child, &status, 0) >= 0 && WEXITSTATUS(status) == 0);
    CHECK(server_exit(name, 0) == 0);
    CHECK(server_exit(name, 1) == 0);
    CHECK(transactions(name) == 0);
    CHECK(concurrent_endpoints(name) == 0);
    CHECK(!rpc_load(name, 1) && !rpc_load(name, 2));
    CHECK(!close_race(name));
    printf("msgtest: PASS\n");
    return 0;
}
