#include <ewoksys/ipc_msg.h>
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
    printf("msgtest: PASS\n");
    return 0;
}
