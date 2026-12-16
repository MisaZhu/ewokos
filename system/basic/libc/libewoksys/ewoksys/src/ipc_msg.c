#include <ewoksys/ipc_msg.h>
#include <ewoksys/syscall.h>

static int request(uint32_t op, uint32_t handle, void* data) {
    int rc;
    do {
        rc = (int)syscall3(SYS_IPC_MSG, op, handle, (ewokos_addr_t)data);
    } while(rc == IPC_MSG_AGAIN && (op == EWOK_MB_SEND || op == EWOK_MB_CALL ||
                op == EWOK_MB_RECEIVE || op == EWOK_MB_WAIT));
    return rc;
}

int ipc_endpoint_create(uint32_t capacity, ipc_endpoint_t* endpoint) {
    if(!endpoint)
        return IPC_MSG_INVALID;
    int rc = request(EWOK_MB_CREATE, capacity, 0);
    if(rc <= 0)
        return rc;
    *endpoint = rc;
    return 0;
}

static int named(uint32_t op, uint32_t handle, const char* name) {
    char buf[IPC_NAME_MAX] = {0};
    if(!name || !*name)
        return IPC_MSG_INVALID;
    for(unsigned i = 0; i < sizeof(buf); i++) {
        buf[i] = name[i];
        if(!buf[i])
            return request(op, handle, buf);
    }
    return IPC_MSG_INVALID;
}

int ipc_publish(ipc_endpoint_t endpoint, const char* name) {
    return named(EWOK_MB_PUBLISH, endpoint, name);
}

int ipc_connect(const char* name, ipc_conn_t* conn) {
    if(!conn)
        return IPC_MSG_INVALID;
    int rc = named(EWOK_MB_CONNECT, 0, name);
    if(rc <= 0)
        return rc;
    *conn = rc;
    return 0;
}

int ipc_endpoint_close(ipc_endpoint_t endpoint) {
    return request(EWOK_MB_CLOSE, endpoint, 0);
}

int ipc_disconnect(ipc_conn_t conn) {
    return request(EWOK_MB_DISCONNECT, conn, 0);
}

#define SCALAR_ARGS ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a, \
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d

int ipc_send_scalar(SCALAR_ARGS) {
    ipc_message_t msg = {IPC_MSG_SCALAR, opcode, {a, b, c, d}};
    return request(EWOK_MB_SEND, conn, &msg);
}

int ipc_try_send(SCALAR_ARGS) {
    ipc_message_t msg = {IPC_MSG_SCALAR, opcode, {a, b, c, d}};
    return request(EWOK_MB_TRY_SEND, conn, &msg);
}

int ipc_call_scalar(SCALAR_ARGS, ewokos_addr_t* result) {
    if(!result)
        return IPC_MSG_INVALID;
    ipc_envelope_t env = {.msg = {IPC_MSG_CALL, opcode, {a, b, c, d}}};
    int rc = request(EWOK_MB_CALL, conn, &env);
    if(rc != 0)
        return rc;
    /* Once accepted, retries can only wait for this token, never resend. */
    ipc_msg_result_t reply = {env.reply, 0};
    rc = request(EWOK_MB_WAIT, 0, &reply);
    if(rc == 0)
        *result = reply.value;
    return rc;
}

int ipc_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env) {
    return request(EWOK_MB_RECEIVE, endpoint, env);
}

int ipc_try_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env) {
    return request(EWOK_MB_TRY_RECEIVE, endpoint, env);
}

int ipc_reply_scalar(ipc_reply_t reply, ewokos_addr_t value) {
    ipc_msg_result_t result = {reply, value};
    return request(EWOK_MB_REPLY, 0, &result);
}
