#ifndef EWOKSYS_IPC_MSG_H
#define EWOKSYS_IPC_MSG_H
#include <ipc_msg.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Return zero on success. Negative IPC_MSG_* codes describe other outcomes. */
int ipc_endpoint_create(uint32_t capacity, ipc_endpoint_t* endpoint);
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
int ipc_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env);
int ipc_try_receive(ipc_endpoint_t endpoint, ipc_envelope_t* env);
int ipc_reply_scalar(ipc_reply_t reply, ewokos_addr_t value);

/* Deadlines are absolute kernel_tic microseconds. Zero means unlimited.
 * Async submits never wait for space. A ticket belongs to its calling task.
 * All request APIs set the message type to IPC_MSG_CALL. */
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
#ifdef __cplusplus
}
#endif
#endif
