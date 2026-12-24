#ifndef EWOKSYS_IPC_MSG_H
#define EWOKSYS_IPC_MSG_H
#include <ipc_msg.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Return zero on success. Negative IPC_MSG_* codes describe other outcomes. */
int ipc_endpoint_create(uint32_t capacity, ipc_endpoint_t* endpoint);
/* Opt in to IPC_ACCEPT_MOVE and/or IPC_ACCEPT_CAP. Ordinary endpoints
 * refuse transfers. Successful receive commits the transfer without reply. */
int ipc_endpoint_create_ex(uint32_t capacity, uint32_t accepts, ipc_endpoint_t* endpoint);
int ipc_publish(ipc_endpoint_t endpoint, const char* name);
int ipc_endpoint_close(ipc_endpoint_t endpoint);
int ipc_connect(const char* name, ipc_conn_t* conn);
int ipc_disconnect(ipc_conn_t conn);
int ipc_send_scalar(ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a,
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d);
int ipc_try_send(ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a,
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d);
int ipc_call_scalar(ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a,
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d, ewokos_addr_t* result);
/* AArch64 register rendezvous when possible, otherwise queued scalar RPC.
 * Both entry points preserve the same one-word reply and FIFO semantics. */
int ipc_fast_call(ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a,
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d, ewokos_addr_t* result);
/* Bind this serving thread, or opt this client into the advertised core. */
int ipc_server_bind(ipc_endpoint_t ep, unsigned core);
int ipc_follow_service(ipc_conn_t conn);
int ipc_sched_stats(ipc_sched_stats_t* stats);
int ipc_set_budget(uint32_t usec);
/* Non-accumulating CPU credit. Use ipc_set_budget to exit periodic mode. */
int ipc_set_periodic_budget(uint32_t quota_us, uint32_t period_us);
int ipc_server_adaptive(ipc_endpoint_t ep, int enabled);
int ipc_core_stats(unsigned core, ipc_core_stats_t* stats);
int ipc_call_donate(ipc_conn_t conn, uint32_t opcode, ewokos_addr_t a,
        ewokos_addr_t b, ewokos_addr_t c, ewokos_addr_t d, ewokos_addr_t* result);
int ipc_fast_stats(ipc_fast_stats_t* stats);
int ipc_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env);
int ipc_try_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env);
int ipc_reply_scalar(ipc_reply_t reply, ewokos_addr_t value);

/* Deadlines are absolute kernel_tic microseconds. Zero means unlimited.
 * Async submits never wait for space. A ticket belongs to its calling task.
 * Scalar call APIs set the message type to IPC_MSG_CALL. */
int ipc_call_async(ipc_conn_t conn, const ipc_message_t* msg, ipc_ticket_t* ticket);
int ipc_call_async_until(ipc_conn_t conn, const ipc_message_t* msg,
        uint64_t deadline, ipc_ticket_t* ticket);
int ipc_call_until(ipc_conn_t conn, const ipc_message_t* msg,
        uint64_t deadline, ewokos_addr_t* result);
/* A wait may shorten the transaction deadline. Timeout consumes the ticket.
 * try_wait leaves it live on IPC_MSG_AGAIN. */
int ipc_wait(ipc_ticket_t ticket, ewokos_addr_t* result, uint64_t deadline);
int ipc_try_wait(ipc_ticket_t ticket, ewokos_addr_t* result);
/* 0: withdrawn. DELIVERED: reply abandoned, side effects possible.
 * BUSY: a reply won the race, collect it with ipc_wait. */
int ipc_cancel(ipc_ticket_t ticket);
int ipc_reply_receive(ipc_endpoint_t endpoint, ipc_reply_t reply,
        ewokos_addr_t value, ipc_envelope_t* next);

/* A move consumes one exclusive RW mapping on delivery. A grant copies a
 * non-root CAP_GRANT slot with an explicit, nonempty subset of its rights.
 * Async ticket storage must remain outside the moved object. Wait returns
 * zero with result 0 on delivery. Deadlines are absolute uptime in us. */
int ipc_move(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle, uint64_t deadline);
int ipc_move_async(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ipc_ticket_t* ticket);
int ipc_grant(ipc_conn_t conn, uint32_t opcode, uint32_t slot, uint32_t rights, uint64_t deadline);
int ipc_grant_async(ipc_conn_t conn, uint32_t opcode, uint32_t slot, uint32_t rights,
        uint64_t deadline, ipc_ticket_t* ticket);
int ipc_moved_buffer(const ipc_envelope_t* env, ipc_buffer_t* out);

/* One versioned packet service per process. Resolve validates the live
 * endpoint and refreshes the supplied connection. Zero-initialize on first use. */
int ipc_advertise(ipc_endpoint_t ep, uint32_t features);
int ipc_resolve(int pid, ipc_service_t* service);
int ipc_packet_submit(ipc_conn_t conn, ipc_packet_t* packet);
int ipc_packet_receive(ipc_endpoint_t ep, ipc_packet_t* packet);
int ipc_packet_reply(ipc_packet_t* packet);
/* Overwrite the replied packet with the next request. On error a zero
 * reply token means the previous reply has already been committed. */
int ipc_packet_reply_receive(ipc_endpoint_t ep, ipc_packet_t* packet);
/* Receiver only. 1 asks a handler to stop at a safe point and reply.
 * A delivered loan cannot be revoked by ipc_cancel (IPC_MSG_BUSY). */
int ipc_packet_cancel_pending(ipc_reply_t token);
int ipc_packet_wait(ipc_packet_t* packet);
int ipc_packet_stats(ipc_packet_stats_t* out);
/* Returns a ready index (including closure), or a negative error. */
int ipc_wait_any(const ipc_waitset_t* set);

/* Whole-object loans. A successful submission suspends the sole owner
 * mapping until completion. Keep ticket/result storage outside the buffer.
 * Deadline: absolute kernel uptime in us, 0 for no deadline. */
int ipc_lend(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ewokos_addr_t* result);
int ipc_lend_mut(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint64_t deadline, ewokos_addr_t* result);
int ipc_lend_async(ipc_conn_t conn, uint32_t opcode, ipc_mem_t handle,
        uint32_t rights, uint64_t deadline, ipc_ticket_t* ticket);
/* View is valid only while the transaction is live. It can be revoked
 * when the caller cancels, times out, exits or replaces its image. */
int ipc_borrow_view(const ipc_envelope_t* env, ipc_borrow_view_t* view);
int ipc_return_memory(ipc_reply_t reply, ewokos_addr_t result);
#ifdef __cplusplus
}
#endif
#endif
