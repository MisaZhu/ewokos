#ifndef EWOK_IPC_MSG_ABI_H
#define EWOK_IPC_MSG_ABI_H

#include <stdint.h>
#include <ewokos_config.h>

#define IPC_NAME_MAX 32
#define IPC_QUEUE_MAX 64
typedef uint32_t ipc_endpoint_t;
typedef uint32_t ipc_conn_t;
typedef uint64_t ipc_reply_t;

enum {
    IPC_MSG_SCALAR = 1, IPC_MSG_CALL
};
enum {
    IPC_MSG_AGAIN = -11, IPC_MSG_INVALID = -2, IPC_MSG_CLOSED = -3,
    IPC_MSG_NOMEM = -4, IPC_MSG_BUSY = -5, IPC_MSG_DENIED = -6,
    IPC_MSG_LIMIT = -7, IPC_MSG_SELF = -8
};

typedef struct {
    uint32_t type, opcode;
    ewokos_addr_t args[4];
} ipc_message_t;

typedef struct {
    ipc_message_t msg;
    ipc_reply_t reply; /* zero for one-way messages */
    int32_t sender_pid;
    uint32_t sender_uuid;
} ipc_envelope_t;

/* SYS_IPC_MSG(op, handle, in_out). Handles are positive signed integers. */
enum {
    EWOK_MB_CREATE = 1, EWOK_MB_PUBLISH, EWOK_MB_CONNECT, EWOK_MB_DISCONNECT, EWOK_MB_CLOSE,
    EWOK_MB_SEND, EWOK_MB_TRY_SEND, EWOK_MB_CALL, EWOK_MB_WAIT, EWOK_MB_RECEIVE,
    EWOK_MB_TRY_RECEIVE, EWOK_MB_REPLY
};
typedef struct {
    ipc_reply_t token;
    ewokos_addr_t value;
} ipc_msg_result_t;
#endif
