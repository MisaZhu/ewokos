#ifndef EWOK_IPC_MSG_ABI_H
#define EWOK_IPC_MSG_ABI_H

#include <stdint.h>
#include <ewokos_config.h>

#define IPC_NAME_MAX 32
#define IPC_QUEUE_MAX 64
#define IPC_TICKET_MAX 16 /* per calling task */
typedef uint32_t ipc_endpoint_t;
typedef uint32_t ipc_conn_t;
typedef uint64_t ipc_reply_t;
typedef uint64_t ipc_ticket_t;

enum {
    IPC_MSG_SCALAR = 1, IPC_MSG_CALL, IPC_MSG_BORROW, IPC_MSG_BORROW_MUT,
    IPC_MSG_MOVE, IPC_MSG_CAP, IPC_MSG_INLINE
};
enum {
    IPC_MSG_AGAIN = -11, IPC_MSG_INVALID = -2, IPC_MSG_CLOSED = -3,
    IPC_MSG_NOMEM = -4, IPC_MSG_BUSY = -5, IPC_MSG_DENIED = -6,
    IPC_MSG_LIMIT = -7, IPC_MSG_SELF = -8,
    IPC_MSG_TIMEOUT = -9, IPC_MSG_DELIVERED = -10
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
    EWOK_MB_TRY_RECEIVE, EWOK_MB_REPLY,
    EWOK_MB_ASYNC, EWOK_MB_CALL_UNTIL, EWOK_MB_WAIT_UNTIL,
    EWOK_MB_TRY_WAIT, EWOK_MB_CANCEL, EWOK_MB_REPLY_RECEIVE,
    EWOK_MB_BUFFER_ALLOC, EWOK_MB_BUFFER_MAP, EWOK_MB_BUFFER_UNMAP,
    EWOK_MB_BUFFER_FREE, EWOK_MB_BUFFER_INFO,
    EWOK_MB_LEND, EWOK_MB_LEND_ASYNC,
    EWOK_MB_CREATE_EX, EWOK_MB_MOVE, EWOK_MB_MOVE_ASYNC,
    EWOK_MB_GRANT, EWOK_MB_GRANT_ASYNC,
    EWOK_MB_ADVERTISE, EWOK_MB_RESOLVE, EWOK_MB_PACKET, EWOK_MB_PACKET_RECV,
    EWOK_MB_PACKET_REPLY, EWOK_MB_PACKET_WAIT, EWOK_MB_WAIT_ANY, EWOK_MB_STATS, EWOK_MB_CANCEL_PENDING,
    EWOK_MB_POSIX, EWOK_MB_EPOCH, EWOK_MB_SLEEP, EWOK_MB_WATCH,
    EWOK_MB_REG_CALL, EWOK_MB_REG_RECV, EWOK_MB_REG_REPLY,
    EWOK_MB_PACKET_REPLY_RECV, EWOK_MB_FAST_STATS, EWOK_MB_REG_REPLY_RECV,
    EWOK_MB_SCHED_STATS, EWOK_MB_SERVER_BIND, EWOK_MB_FOLLOW,
    EWOK_MB_BUDGET, EWOK_MB_REG_DONATE,
    EWOK_MB_CORE_STATS, EWOK_MB_PERIODIC, EWOK_MB_ADAPT,
    EWOK_MB_SHARD_STATS,
    EWOK_MB_REGION_REGISTER, EWOK_MB_REGION_UNREGISTER,
    EWOK_MB_REGION_SUBMIT, EWOK_MB_REGION_STATS,
    EWOK_MB_BUFFER_ALLOC_DMA, EWOK_MB_BUFFER_PIN, EWOK_MB_BUFFER_UNPIN,
    EWOK_MB_DMA_BEGIN, EWOK_MB_DMA_END, EWOK_MB_DMA_STATS,
    EWOK_MB_REGION_CALL
};

typedef struct {
    uint64_t calls, replies, fallback;
} ipc_shard_stats_t;
typedef struct {
    ipc_reply_t token;
    ewokos_addr_t value;
} ipc_msg_result_t;

/* New operations extend the original wire layouts without changing their size.
 * Deadline is absolute kernel uptime in microseconds, zero means unlimited. */
typedef struct {
    ipc_envelope_t env;
    uint64_t deadline;
} ipc_submit_t;

typedef struct {
    ipc_msg_result_t result;
    uint64_t deadline;
} ipc_timed_wait_t;

/* Transfers complete on receive (reply == 0). MOVE delivers a new local
 * buffer handle in args[0]. CAP delivers slot, type, rights in args[0..2]. */
#define IPC_ACCEPT_MOVE 1u
#define IPC_ACCEPT_CAP  2u

/* Managed memory objects. The descriptor is a snapshot, not authority. */
typedef uint32_t ipc_mem_t;
#define IPC_BUFFER_READ  1u
#define IPC_BUFFER_WRITE 2u
#define IPC_BUFFER_RW    (IPC_BUFFER_READ | IPC_BUFFER_WRITE)
#define IPC_BUFFER_MAX_SIZE (16u * 1024u * 1024u)
#define IPC_BUFFER_MAX_COUNT 64u
#define IPC_BUFFER_MAX_BYTES (64u * 1024u * 1024u)

typedef struct {
    void* addr;
    ipc_mem_t handle;
    uint32_t size;       /* requested bytes */
    uint32_t capacity;   /* page-rounded backing */
    uint32_t rights;
    uint32_t map_refs;
} ipc_buffer_t;

/* The registration is scoped to one owner address space and one live
 * connection. Generation changes even when registering the same buffer. */
#define IPC_REGION_MAX_COUNT 16u
#define IPC_REGION_MAX_BYTES (16u * 1024u * 1024u)
typedef struct {
    uint32_t id, generation;
} ipc_region_t;
typedef struct {
    ipc_mem_t handle;
    uint32_t rights;
    uint32_t offset, length; /* zero pair selects the whole allocation */
    ipc_region_t region;
} ipc_region_request_t;
typedef struct {
    uint32_t active, bytes, inflight, pins;
    uint64_t maps, reuses;
} ipc_region_stats_t;
typedef struct {
    uint32_t id, generation;
    ewokos_addr_t phys;
    uint32_t size;
} ipc_dma_pin_t;

/* The global device budget includes pages awaiting confirmed quiescence. */
#define IPC_DMA_MAX_DEVICES 64u
#define IPC_DMA_MAX_BYTES (16u * 1024u * 1024u)
typedef struct {
    uint32_t holds, bytes;
    uint32_t quarantined, quarantined_bytes;
} ipc_dma_stats_t;

/* Borrow uses the existing four words, preserving the scalar envelope ABI.
 * On submission args[0] is the owner's handle, args[1] the requested rights.
 * On delivery the kernel replaces all four with addr, size, capacity, rights. */
typedef struct {
    void* addr;
    uint32_t size, capacity, rights;
} ipc_borrow_view_t;

/* Versioned, process-bound packet services. Connection IDs never recycle. */
#define IPC_PACKET_VERSION 1u
#define IPC_INLINE_MAX 512u
#define IPC_SERVICE_REGION (1u << 30) /* accepts explicitly shared views */
#define IPC_SERVICE_PRIVATE (1u << 31) /* require CAP_EP + CAP_X */
typedef struct {
    uint32_t version, features, uuid;
    ipc_conn_t conn;
} ipc_service_t;

/* Same prefix as ipc_submit_t. Only length bytes of data are meaningful.
 * deadline limits queueing for loans. Delivered packet loans stay mapped
 * until the receiver replies or exits. */
typedef struct {
    ipc_envelope_t env;
    uint64_t deadline;
    ipc_mem_t handle;
    uint32_t rights, length;
    int32_t result;
    uint8_t data[IPC_INLINE_MAX];
} ipc_packet_t;

/* Cumulative kernel counters. AArch64 ticks are CNTVCT units. */
typedef struct {
    uint64_t attempts, direct, remote, reg_replies, combined;
    uint64_t call_hits, packet_hits, payload_bytes;
    uint64_t match_ticks, service_ticks, reply_ticks, frequency;
} ipc_fast_stats_t;

/* Separate query keeps Phase 11's copyout size stable. */
#define IPC_BUDGET_MAX_US 10000u
typedef struct {
    uint64_t direct_returns, remote_calls, remote_returns, boosts;
    uint64_t donations, exhausted, charged_us, binds, follows;
    uint32_t base_priority, effective_priority, available_us, borrowed_us;
} ipc_sched_stats_t;

/* Per-core cumulative histograms. Bucket i covers up to 2^i microseconds,
 * with the last bucket also absorbing overflow. */
#define IPC_TRACE_BINS 17
enum {
    IPC_TRACE_LOCK, IPC_TRACE_MATCH, IPC_TRACE_REQUEST_WAKE, IPC_TRACE_REQUEST_RUN,
    IPC_TRACE_SERVICE, IPC_TRACE_REPLY_WAKE, IPC_TRACE_REPLY_RUN, IPC_TRACE_STAGES
};
typedef struct {
    uint64_t samples, total_ticks, max_ticks;
    uint32_t bins[IPC_TRACE_BINS];
} ipc_stage_stats_t;
typedef struct {
    uint64_t frequency, posted, kicks, coalesced, drained, peak;
    uint64_t local_matches, remote_matches, cache_hits, cache_misses;
    uint64_t migrations, refills;
    uint32_t pending, cached_calls, cached_packets, cached_waiters;
    ipc_stage_stats_t stage[IPC_TRACE_STAGES];
} ipc_core_stats_t;

typedef struct {
    uint32_t submitted, received, replies, borrowed, expired, waits;
} ipc_packet_stats_t;

typedef struct {
    uint64_t deadline;
    uint32_t count;
    ipc_ticket_t tickets[IPC_TICKET_MAX];
    ipc_endpoint_t endpoints[IPC_TICKET_MAX]; /* exactly one source per index */
} ipc_waitset_t;
#endif
