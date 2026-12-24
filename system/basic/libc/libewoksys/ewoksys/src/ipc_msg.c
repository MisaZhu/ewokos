#include <ewoksys/ipc_msg.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/syscall.h>

static int request(uint32_t op, uint32_t handle, void* data) {
    int rc;
    do {
        rc = (int)syscall3(SYS_IPC_MSG, op, handle, (ewokos_addr_t)data);
    } while(rc == IPC_MSG_AGAIN && (op == EWOK_MB_SEND || op == EWOK_MB_CALL ||
                op == EWOK_MB_RECEIVE || op == EWOK_MB_WAIT ||
                op == EWOK_MB_CALL_UNTIL || op == EWOK_MB_WAIT_UNTIL ||
                op == EWOK_MB_PACKET_RECV || op == EWOK_MB_PACKET_WAIT ||
                op == EWOK_MB_WAIT_ANY || op == EWOK_MB_LEND || op == EWOK_MB_MOVE || op == EWOK_MB_GRANT));
    return rc;
}

int ipc_endpoint_create(uint32_t capacity, ipc_endpoint_t* endpoint) {
    return ipc_endpoint_create_ex(capacity, 0, endpoint);
}

int ipc_endpoint_create_ex(uint32_t capacity, uint32_t accepts, ipc_endpoint_t* endpoint) {
    if(!endpoint)
        return IPC_MSG_INVALID;
    int rc = accepts ? (int)syscall3(SYS_IPC_MSG, EWOK_MB_CREATE_EX, capacity, accepts) :
        request(EWOK_MB_CREATE, capacity, 0);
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

int ipc_fast_stats(ipc_fast_stats_t* stats) {
    return stats ? request(EWOK_MB_FAST_STATS, 0, stats) : IPC_MSG_INVALID;
}

int ipc_call_scalar(SCALAR_ARGS, ewokos_addr_t* result) {
    return ipc_fast_call(conn, opcode, a, b, c, d, result);
}

int ipc_server_bind(ipc_endpoint_t ep, unsigned core) {
    return syscall3(SYS_IPC_MSG, EWOK_MB_SERVER_BIND, ep, core);
}

int ipc_follow_service(ipc_conn_t conn) {
    return syscall3(SYS_IPC_MSG, EWOK_MB_FOLLOW, conn, 0);
}

int ipc_sched_stats(ipc_sched_stats_t* stats) {
    return request(EWOK_MB_SCHED_STATS, 0, stats);
}

int ipc_core_stats(unsigned core, ipc_core_stats_t* stats) {
    return request(EWOK_MB_CORE_STATS, core, stats);
}

int ipc_set_periodic_budget(uint32_t quota_us, uint32_t period_us) {
    return syscall3(SYS_IPC_MSG, EWOK_MB_PERIODIC, quota_us, period_us);
}

int ipc_server_adaptive(ipc_endpoint_t ep, int enabled) {
    return syscall3(SYS_IPC_MSG, EWOK_MB_ADAPT, ep, enabled);
}

int ipc_set_budget(uint32_t usec) {
    return syscall3(SYS_IPC_MSG, EWOK_MB_BUDGET, usec, 0);
}

static int scalar_rpc(SCALAR_ARGS, ewokos_addr_t* result, int donate) {
#ifndef __aarch64__
    if(donate) return IPC_MSG_DENIED;
#endif
    if(!result)
        return IPC_MSG_INVALID;
#ifdef __aarch64__
    register uintptr_t x0 __asm__("x0") = SYS_IPC_MSG;
    register uintptr_t x1 __asm__("x1") = donate ? EWOK_MB_REG_DONATE : EWOK_MB_REG_CALL;
    register uintptr_t x2 __asm__("x2") = conn;
    register uintptr_t x3 __asm__("x3") = opcode;
    register uintptr_t x4 __asm__("x4") = a;
    register uintptr_t x5 __asm__("x5") = b;
    register uintptr_t x6 __asm__("x6") = c;
    register uintptr_t x7 __asm__("x7") = d;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1)
        : "r"(x2), "r"(x3), "r"(x4), "r"(x5), "r"(x6), "r"(x7) : "memory", "cc");
    if(!x0) {
        *result = x1;
        return 0;
    }
    if((int)x0 == IPC_MSG_AGAIN) return ipc_wait(x1, result, 0);
    if(donate || (int)x0 != IPC_MSG_BUSY) return (int)x0;
#endif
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

int ipc_fast_call(SCALAR_ARGS, ewokos_addr_t* result) {
    return scalar_rpc(conn, opcode, a, b, c, d, result, 0);
}

int ipc_call_donate(SCALAR_ARGS, ewokos_addr_t* result) {
    return scalar_rpc(conn, opcode, a, b, c, d, result, 1);
}

#ifdef __aarch64__
static int receive_registers(unsigned op, ipc_endpoint_t endpoint, ipc_envelope_t* env) {
    for(;;) {
        register uintptr_t x0 __asm__("x0") = SYS_IPC_MSG;
        register uintptr_t x1 __asm__("x1") = op;
        register uintptr_t x2 __asm__("x2") = endpoint;
        register uintptr_t x3 __asm__("x3") = (uintptr_t)env;
        register uintptr_t x4 __asm__("x4"), x5 __asm__("x5"), x6 __asm__("x6");
        register uintptr_t x7 __asm__("x7"), x8 __asm__("x8");
        __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3),
            "=r"(x4), "=r"(x5), "=r"(x6), "=r"(x7), "=r"(x8) :: "memory", "cc");
        if((int)x0 == IPC_MSG_AGAIN) {
            op = EWOK_MB_REG_RECV; /* combined reply already committed */
            continue;
        }
        if(x0 != 1) return (int)x0;
        *env = (ipc_envelope_t){.msg = {IPC_MSG_CALL, x4, {x5, x6, x7, x8}},
            .reply = x1, .sender_pid = x2, .sender_uuid = x3};
        return 0;
    }
}
#endif

int ipc_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env) {
#ifdef __aarch64__
    return receive_registers(EWOK_MB_REG_RECV, endpoint, env);
#else
    return request(EWOK_MB_RECEIVE, endpoint, env);
#endif
}

int ipc_try_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env) {
    return request(EWOK_MB_TRY_RECEIVE, endpoint, env);
}

int ipc_reply_scalar(ipc_reply_t reply, ewokos_addr_t value) {
#ifdef __aarch64__
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_REG_REPLY, reply, value);
#else
    ipc_msg_result_t result = {reply, value};
    return request(EWOK_MB_REPLY, 0, &result);
#endif
}

static int submit(uint32_t op, ipc_conn_t conn, const ipc_message_t* msg,
        uint64_t deadline, ipc_ticket_t* ticket) {
    if(!msg || !ticket)
        return IPC_MSG_INVALID;
    ipc_submit_t req = {.env.msg = *msg, .deadline = deadline};
    int rc = request(op, conn, &req);
    if(rc == 0)
        *ticket = req.env.reply;
    return rc;
}

int ipc_call_async_until(ipc_conn_t conn, const ipc_message_t* msg,
        uint64_t deadline, ipc_ticket_t* ticket) {
    return submit(EWOK_MB_ASYNC, conn, msg, deadline, ticket);
}

int ipc_call_async(ipc_conn_t conn, const ipc_message_t* msg, ipc_ticket_t* ticket) {
    return ipc_call_async_until(conn, msg, 0, ticket);
}

static int collect(uint32_t op, ipc_ticket_t ticket, ewokos_addr_t* result,
        uint64_t deadline) {
    if(!result || !ticket)
        return IPC_MSG_INVALID;
    ipc_timed_wait_t req = {.result.token = ticket, .deadline = deadline};
    int rc = request(op, 0, &req);
    if(rc == 0)
        *result = req.result.value;
    return rc;
}

int ipc_wait(ipc_ticket_t ticket, ewokos_addr_t* result, uint64_t deadline) {
    return collect(EWOK_MB_WAIT_UNTIL, ticket, result, deadline);
}

int ipc_try_wait(ipc_ticket_t ticket, ewokos_addr_t* result) {
    return collect(EWOK_MB_TRY_WAIT, ticket, result, 0);
}

int ipc_cancel(ipc_ticket_t ticket) {
    ipc_msg_result_t req = {ticket, 0};
    return request(EWOK_MB_CANCEL, 0, &req);
}

int ipc_call_until(ipc_conn_t conn, const ipc_message_t* msg,
        uint64_t deadline, ewokos_addr_t* result) {
    if(!result)
        return IPC_MSG_INVALID;
    ipc_ticket_t ticket;
    int rc = submit(EWOK_MB_CALL_UNTIL, conn, msg, deadline, &ticket);
    return rc ? rc : ipc_wait(ticket, result, deadline);
}

int ipc_reply_receive(ipc_endpoint_t endpoint, ipc_reply_t reply,
        ewokos_addr_t value, ipc_envelope_t* next) {
    if(!next || !reply)
        return IPC_MSG_INVALID;
    ipc_envelope_t env = {.reply = reply, .msg.args = {value}};
#ifdef __aarch64__
    int rc = receive_registers(EWOK_MB_REG_REPLY_RECV, endpoint, &env);
#else
    int rc = request(EWOK_MB_REPLY_RECEIVE, endpoint, &env);
    /* The reply was committed before parking. Never replay it. */
    if(rc == IPC_MSG_AGAIN)
        return ipc_receive(endpoint, next);
#endif
    if(!rc)
        *next = env;
    return rc;
}

int ipc_lend_async(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint32_t rights, uint64_t deadline, ipc_ticket_t* ticket) {
    ipc_message_t msg = {.opcode = opcode, .args = {handle, rights}};
    return submit(EWOK_MB_LEND_ASYNC, conn, &msg, deadline, ticket);
}

static int lend(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint32_t rights, uint64_t deadline, ewokos_addr_t* result) {
    if(!result)
        return IPC_MSG_INVALID;
    ipc_message_t msg = {.opcode = opcode, .args = {handle, rights}};
    ipc_ticket_t ticket;
    int rc = submit(EWOK_MB_LEND, conn, &msg, deadline, &ticket);
    return rc ? rc : ipc_wait(ticket, result, deadline);
}

int ipc_lend(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ewokos_addr_t* result) {
    return lend(conn, opcode, handle, IPC_BUFFER_READ, deadline, result);
}

int ipc_lend_mut(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ewokos_addr_t* result) {
    return lend(conn, opcode, handle, IPC_BUFFER_RW, deadline, result);
}

int ipc_borrow_view(const ipc_envelope_t* env, ipc_borrow_view_t* view) {
    if(!env || !view || !env->reply ||
            (env->msg.type != IPC_MSG_BORROW && env->msg.type != IPC_MSG_BORROW_MUT))
        return IPC_MSG_INVALID;
    view->addr = (void*)env->msg.args[0];
    view->size = env->msg.args[1];
    view->capacity = env->msg.args[2];
    view->rights = env->msg.args[3];
    return 0;
}

int ipc_return_memory(ipc_reply_t reply, ewokos_addr_t result) {
    return ipc_reply_scalar(reply, result);
}

static int transfer(uint32_t op, ipc_conn_t conn, uint32_t opcode, uint32_t source,
        uint32_t rights, uint64_t deadline, ipc_ticket_t* async_ticket) {
    ipc_message_t msg = {.opcode = opcode, .args = {source, rights}};
    if(op == EWOK_MB_MOVE_ASYNC || op == EWOK_MB_GRANT_ASYNC)
        return submit(op, conn, &msg, deadline, async_ticket);
    ipc_ticket_t ticket;
    ewokos_addr_t result;
    int rc = submit(op, conn, &msg, deadline, &ticket);
    return rc ? rc : ipc_wait(ticket, &result, deadline);
}

int ipc_move(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle, uint64_t deadline) {
    return transfer(EWOK_MB_MOVE, conn, opcode, handle, 0, deadline, NULL);
}

int ipc_move_async(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ipc_ticket_t* ticket) {
    return transfer(EWOK_MB_MOVE_ASYNC, conn, opcode, handle, 0, deadline, ticket);
}

int ipc_grant(ipc_conn_t conn, uint32_t opcode, uint32_t slot, uint32_t rights, uint64_t deadline) {
    return transfer(EWOK_MB_GRANT, conn, opcode, slot, rights, deadline, NULL);
}

int ipc_grant_async(ipc_conn_t conn, uint32_t opcode, uint32_t slot, uint32_t rights,
        uint64_t deadline, ipc_ticket_t* ticket) {
    return transfer(EWOK_MB_GRANT_ASYNC, conn, opcode, slot, rights, deadline, ticket);
}

int ipc_moved_buffer(const ipc_envelope_t* env, ipc_buffer_t* out) {
    if(!env || env->reply || env->msg.type != IPC_MSG_MOVE)
        return IPC_MSG_INVALID;
    return ipc_buffer_info(env->msg.args[0], out);
}

int ipc_advertise(ipc_endpoint_t ep, uint32_t features) {
    ipc_service_t service = {.version = IPC_PACKET_VERSION, .features = features};
    return request(EWOK_MB_ADVERTISE, ep, &service);
}

int ipc_resolve(int pid, ipc_service_t* service) {
    if(!service || pid < 0)
        return IPC_MSG_INVALID;
    service->version = IPC_PACKET_VERSION;
    return request(EWOK_MB_RESOLVE, pid, service);
}

int ipc_packet_submit(ipc_conn_t conn, ipc_packet_t* packet) {
    return request(EWOK_MB_PACKET, conn, packet);
}

int ipc_packet_receive(ipc_endpoint_t ep, ipc_packet_t* packet) {
    return request(EWOK_MB_PACKET_RECV, ep, packet);
}

int ipc_packet_reply_receive(ipc_endpoint_t ep, ipc_packet_t* packet) {
    if(!packet || !packet->env.reply) return IPC_MSG_INVALID;
    int rc = request(EWOK_MB_PACKET_REPLY_RECV, ep, packet);
    return rc == IPC_MSG_AGAIN ? ipc_packet_receive(ep, packet) : rc;
}

int ipc_packet_reply(ipc_packet_t* packet) {
    return request(EWOK_MB_PACKET_REPLY, 0, packet);
}

int ipc_packet_cancel_pending(ipc_reply_t token) {
    return request(EWOK_MB_CANCEL_PENDING, 0, &token);
}

int ipc_packet_wait(ipc_packet_t* packet) {
    return request(EWOK_MB_PACKET_WAIT, 0, packet);
}

int ipc_wait_any(const ipc_waitset_t* set) {
    return request(EWOK_MB_WAIT_ANY, 0, (void*)set);
}

int ipc_packet_stats(ipc_packet_stats_t* out) {
    return request(EWOK_MB_STATS, 0, out);
}
