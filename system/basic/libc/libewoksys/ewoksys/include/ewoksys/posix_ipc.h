#ifndef EWOKSYS_POSIX_IPC_H
#define EWOKSYS_POSIX_IPC_H
#include <posix_ipc.h>
#include <sys/time.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif
int px_call(unsigned op, px_req_t* q, const struct timespec* absolute);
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
