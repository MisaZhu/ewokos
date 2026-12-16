#ifndef EWOKSYS_IPC_MSG_H
#define EWOKSYS_IPC_MSG_H
#include <ipc_msg.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Return zero on success, a negative IPC_MSG_* code on failure. */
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
#ifdef __cplusplus
}
#endif
#endif
