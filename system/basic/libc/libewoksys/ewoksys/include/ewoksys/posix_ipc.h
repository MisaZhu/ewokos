#ifndef EWOKSYS_POSIX_IPC_H
#define EWOKSYS_POSIX_IPC_H
#include <posix_ipc.h>
#include <sys/time.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif
int px_call(unsigned op, px_req_t* q, const struct timespec* absolute);
void px_cost_child(void);
void px_event(void);
void px_signal(unsigned type, ewokos_addr_t id, unsigned events);
int px_watch(uint32_t epoch, uint64_t deadline, const px_key_t* keys, unsigned count);
ewokos_addr_t px_node(int fd);
int ipc_transport_stats(ipc_transport_stats_t* out);
int ipc_transport_trim(void);
int px_epoch(uint32_t* epoch);
int px_sleep(uint32_t epoch, uint64_t deadline);
uint64_t px_now(void);
int px_fail(int error);
int px_local(int fd);
int px_adopt(int handle);
void px_forget(int fd);
int px_duplicate(int fd, int to);
int px_flags(int fd, int set, int flags);
ssize_t px_io(int fd, void* data, size_t n, int writing, unsigned flags, unsigned* actual);
void px_aio_child(void);
/* Process-local accepted native AIO requests, excluding synchronous fallback. */
unsigned ipc_aio_ticket_count(void);

/* Explicit ownership transfer for nonempty standalone ipc_buffer_alloc
 * objects. Success invalidates the sending handle. Free the taken object
 * with ipc_buffer_free. A zero-length head requires mq_receive. */
int ipc_mq_move(int queue, ipc_mem_t handle, size_t length, unsigned priority);
int ipc_mq_take(int queue, ipc_buffer_t* out, unsigned* priority);
/* Exclusive reader only. The contiguous read-only slice lasts until
 * consume, read or close. ENOTSUP means drain copied bytes with read. */
ssize_t ipc_stream_view(int fd, const void** data);
int ipc_stream_consume(int fd, const void* data, size_t length);

enum { IPC_SOURCE_FD, IPC_SOURCE_QUEUE, IPC_SOURCE_TICKET, IPC_SOURCE_ENDPOINT, IPC_SOURCE_AIO };
typedef struct {
    unsigned type;
    int events, revents;
    union {
        int fd;
        int queue;
        ipc_ticket_t ticket;
        ipc_endpoint_t endpoint;
        const struct aiocb* aio;
    } source;
} ipc_source_t;
/* poll-style readiness. Timeout in milliseconds, negative for infinite. */
int ipc_wait_sources(ipc_source_t* sources, size_t count, int timeout);
#ifdef __cplusplus
}
#endif
#endif
