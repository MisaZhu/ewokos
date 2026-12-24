#ifndef EWOK_POSIX_IPC_H
#define EWOK_POSIX_IPC_H
#include <ipc_msg.h>

/* Private ABI, independent of libc errno, poll and fcntl numbering. */
#define PX_NAME 108
#define PX_MAXMSG 64
#define PX_MSGSIZE 8192
#define PX_PRIO 32768
#define PX_STREAM_BYTES 16384u
#define PX_RING_MAX 65536u
#define PX_UID_LIMIT (2u * 1024 * 1024)
#define PX_POOL_LIMIT (512u * 1024)
typedef struct {
    uint32_t objects, handles, messages, live_bytes, uid_bytes, peak_bytes, violations;
    uint32_t pool_bytes, hits, misses, trims, grows, shrinks, audit_errors;
    uint32_t subscriptions, delivered, filtered, page_size;
} ipc_transport_stats_t;
enum { PX_OBJECT=1, PX_NODE, PX_AIO, PX_TICKET, PX_ENDPOINT, PX_LISTENER, PX_PRESENT, PX_VIDEO };
typedef struct { uint64_t id; uint32_t type, events; } px_key_t;
typedef struct { uint64_t deadline; ewokos_addr_t keys; uint32_t count; } px_watch_t;
enum { PX_COPY, PX_SHARED, PX_RING };
enum {
    PX_OPEN, PX_UNLINK, PX_CLOSE, PX_ATTR, PX_SETATTR, PX_SEND, PX_RECV,
    PX_POLL, PX_DUP, PX_SOCKET, PX_PAIR, PX_BIND, PX_LISTEN, PX_CONNECT,
    PX_ACCEPT, PX_SHUT, PX_NAME_LOCAL, PX_NAME_PEER, PX_ARM, PX_DISARM,
    PX_NOTIFIED, PX_PULSE, PX_CHECK, PX_MOVE, PX_TAKE, PX_VIEW, PX_CONSUME, PX_STATS, PX_TRIM,
    PX_MEMFD, PX_RESIZE, PX_MEMSTAT, PX_MAP, PX_UNMAP
};
enum {
    PX_BAD = 101, PX_INVAL, PX_LIMIT, PX_MEMORY, PX_EXISTS, PX_MISSING,
    PX_DENIED, PX_SIZE, PX_AGAIN, PX_BLOCK, PX_PIPE, PX_FAULT, PX_ADDR,
    PX_REFUSED, PX_CONNECTED, PX_NOTCONN, PX_NOTSUP, PX_BUSY, PX_TYPE
};
enum {
    PX_READ = 1, PX_WRITE = 2, PX_NONBLOCK = 4, PX_CREATE = 8,
    PX_EXCL = 16, PX_PEEK = 32, PX_DGRAM = 64, PX_QUEUE = 128, PX_RIGHT = 256,
    PX_HUP = 4, PX_ERROR = 8
};
typedef struct {
    int32_t handle;
    /* SEND/RECV reuse the otherwise unused second descriptor word. */
    __extension__ union { int32_t other; uint32_t route; };
    uint32_t flags, mode, size, count, length, priority;
    ewokos_addr_t data;
    char name[PX_NAME];
} px_req_t;
#endif
