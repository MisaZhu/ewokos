#ifndef EWOKSYS_IPC_ROUTER_H
#define EWOKSYS_IPC_ROUTER_H
#include <ewoksys/ipc_msg.h>
#include <ewoksys/fsinfo.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

#define IPC_IO_OVERFLOW (-4096)
enum {
    IPC_IO_READ = 1, IPC_IO_WRITE = 2, IPC_IO_BLOCK = 4, IPC_IO_KIDS = 8,
    IPC_IO_INLINE = 16, IPC_IO_BORROW = 32,
    IPC_IO_BLOCK_WRITE = 64, IPC_IO_STAGE = 128, IPC_IO_STREAM = 256,
    IPC_IO_SOCKET = 512, IPC_IO_QUERY = 1024, IPC_IO_FRAME = 2048,
    IPC_IO_LIST = 4096, IPC_IO_USB = 8192
};

typedef enum {
    IPC_ROUTE_PROTO, IPC_ROUTE_SHM, IPC_ROUTE_DMA,
    IPC_ROUTE_INLINE, IPC_ROUTE_BORROW, IPC_ROUTE_RING, IPC_ROUTE_COUNT
} ipc_route_t;

typedef struct {
    uint32_t operation, size, features, required;
    int fd;
    int dma, exclusive;
    ipc_conn_t generation;
    uint64_t started;
} ipc_io_request_t;

typedef struct {
    uint32_t calls, failures, bytes, fallback, samples, average_us;
} ipc_route_stats_t;

/* Device packet v1. The driver copies this header out of the byte array
 * before accessing it (off_t may require stricter alignment). */
typedef struct {
    fsinfo_t info;
    off_t offset;
    int32_t fd;
    uint32_t size;
    int32_t error;
} ipc_io_header_t;
#define IPC_IO_INLINE_MAX (IPC_INLINE_MAX - sizeof(ipc_io_header_t))

/* io_alloc promises exclusive access for the duration of synchronous I/O.
 * Only whole, exact, registered objects qualify. Never pass them to free(). */
void* io_alloc(size_t size);
int io_free(void* ptr);
int ipc_memory_query(const void* ptr, size_t size, ipc_buffer_t* info);
void ipc_router_reset_child(void);
int ipc_router_service(int pid, int fd, ipc_service_t* out);
ipc_route_t ipc_router_select(const ipc_io_request_t* request);
void ipc_router_stats(ipc_route_stats_t* out);
void ipc_router_sample(const ipc_io_request_t* request, ipc_route_t route, int result);
void ipc_router_measure(ipc_route_t route, int result, int fallback, unsigned us);
void ipc_router_record(ipc_route_t route, int result, int fallback);
/* Per process. PACKET prefers packets, never overrides service capabilities. */
enum { IPC_MODE_AUTO, IPC_MODE_LEGACY, IPC_MODE_PACKET, IPC_MODE_REGION };
/* Registered transfers are included in IPC_ROUTE_BORROW. REGION prefers
 * registered staging for ordinary buffers, PACKET forces temporary loans. */
typedef struct {
    uint32_t registrations, submissions, hits, failures;
} ipc_router_region_stats_t;
void ipc_router_region_stats(ipc_router_region_stats_t* out);
/* Release idle mappings, retire active ones after their last reply. */
void ipc_router_trim_regions(void);
int ipc_router_set_mode(int mode);
int ipc_router_get_mode(void);
int ipc_router_threshold(uint32_t bytes);
/* Begin and finish must run on the same task. Once accepted the caller
 * owns a live ticket and may not replay the request on another transport. */
typedef struct {
    ipc_packet_t packet;
    ipc_route_t route;
    uint64_t start;
    void* staging;
    unsigned region_slot;
} ipc_io_pending_t;
int ipc_router_begin(int pid, int fd, fsinfo_t* info, off_t offset, void* data,
        ipc_io_request_t* request, ipc_io_pending_t* pending);
int ipc_router_finish(ipc_io_pending_t* pending, ipc_io_request_t* request,
        fsinfo_t* info, void* data);
/* Returns 1 when a packet was submitted (including an indeterminate result),
 * 0 only when the legacy backend can safely execute. */
int ipc_router_io(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* request, int* result);
#ifdef __cplusplus
}
#endif
#endif
