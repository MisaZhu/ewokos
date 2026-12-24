/*
 * Legacy-kernel compatibility for the Native Shell userland.
 *
 * origin-kernel deliberately keeps the upstream kernel unchanged. Native
 * Shell and the X server still share the router/POSIX IPC headers with the
 * v0.1.0 tree, so provide the legacy behaviour these callers already fall
 * back to: no packet/region transport, no POSIX IPC backend, and only the
 * small DMA helper surface used by the virtio block driver.
 */
#include <ewoksys/ipc_router.h>
#include <ewoksys/ipc_buffer.h>
#include <ewoksys/posix_ipc.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/dma.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>

/* ---- router / device-route compatibility ---- */

static int serial_route;
static pthread_mutex_t serial_lock = PTHREAD_MUTEX_INITIALIZER;

void device_route_serial(void) {
    serial_route = 1;
}

void device_route_lock(void) {
    if(serial_route)
        pthread_mutex_lock(&serial_lock);
}

void device_route_unlock(void) {
    if(serial_route)
        pthread_mutex_unlock(&serial_lock);
}

void device_route_queries(const int* commands, unsigned count) {
    (void)commands;
    (void)count;
}

void device_route_adaptive(void) {
}

void device_enable_router(uint32_t features) {
    (void)features;
}

int ipc_router_get_mode(void) {
    return IPC_MODE_LEGACY;
}

int ipc_router_set_mode(int mode) {
    (void)mode;
    return -1;
}

int ipc_router_threshold(uint32_t bytes) {
    (void)bytes;
    return -1;
}

int ipc_router_service(int pid, int fd, ipc_service_t* out) {
    (void)pid;
    (void)fd;
    if(out)
        memset(out, 0, sizeof(*out));
    return -1;
}

ipc_route_t ipc_router_select(const ipc_io_request_t* request) {
    (void)request;
    return IPC_ROUTE_PROTO;
}

void ipc_router_stats(ipc_route_stats_t* out) {
    if(out)
        memset(out, 0, sizeof(*out));
}

void ipc_router_sample(const ipc_io_request_t* request, ipc_route_t route, int result) {
    (void)request;
    (void)route;
    (void)result;
}

void ipc_router_measure(ipc_route_t route, int result, int fallback, unsigned us) {
    (void)route;
    (void)result;
    (void)fallback;
    (void)us;
}

void ipc_router_record(ipc_route_t route, int result, int fallback) {
    (void)route;
    (void)result;
    (void)fallback;
}

void ipc_router_region_stats(ipc_router_region_stats_t* out) {
    if(out)
        memset(out, 0, sizeof(*out));
}

void ipc_router_trim_regions(void) {
}

void ipc_router_reset_child(void) {
}

int ipc_router_begin(int pid, int fd, fsinfo_t* info, off_t offset, void* data,
        ipc_io_request_t* request, ipc_io_pending_t* pending) {
    (void)pid;
    (void)fd;
    (void)info;
    (void)offset;
    (void)data;
    (void)request;
    (void)pending;
    return 0;
}

int ipc_router_finish(ipc_io_pending_t* pending, ipc_io_request_t* request,
        fsinfo_t* info, void* data) {
    (void)pending;
    (void)request;
    (void)info;
    (void)data;
    return 0;
}

int ipc_router_io(int pid, int fd, fsinfo_t* info, off_t offset,
        void* data, ipc_io_request_t* request, int* result) {
    (void)pid;
    (void)fd;
    (void)info;
    (void)offset;
    (void)data;
    (void)request;
    (void)result;
    return 0;
}

void* io_alloc(size_t size) {
    return malloc(size);
}

int io_free(void* ptr) {
    free(ptr);
    return 0;
}

int ipc_memory_query(const void* ptr, size_t size, ipc_buffer_t* info) {
    (void)ptr;
    (void)size;
    if(info)
        memset(info, 0, sizeof(*info));
    return -1;
}

/* ---- POSIX IPC compatibility ---- */

void px_signal(unsigned type, ewokos_addr_t id, unsigned events) {
    (void)type;
    (void)id;
    (void)events;
}

int px_epoch(uint32_t* value) {
    if(value)
        *value = 0;
    return -1;
}

int px_watch(uint32_t epoch, uint64_t deadline, const px_key_t* keys, unsigned count) {
    (void)epoch;
    (void)deadline;
    (void)keys;
    (void)count;
    return -1;
}

uint64_t px_now(void) {
    return 0;
}

int px_sleep(uint32_t epoch, uint64_t deadline) {
    (void)epoch;
    (void)deadline;
    return -1;
}

int px_fail(int error) {
    errno = error;
    return -1;
}

/* ---- managed DMA buffer fallback ---- */

#define LEGACY_DMA_SLOTS 16
static struct {
    ewokos_addr_t addr;
    uint32_t size;
} legacy_dma[LEGACY_DMA_SLOTS];

int ipc_buffer_alloc_dma(size_t size, ipc_buffer_t* out) {
    if(!out || !size || size > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    int slot = -1;
    for(int i = 0; i < LEGACY_DMA_SLOTS; i++) {
        if(!legacy_dma[i].addr) {
            slot = i;
            break;
        }
    }
    if(slot < 0)
        return IPC_MSG_LIMIT;
    ewokos_addr_t addr = dma_alloc((uint32_t)size);
    if(!addr)
        return IPC_MSG_NOMEM;
    legacy_dma[slot].addr = addr;
    legacy_dma[slot].size = (uint32_t)size;
    memset(out, 0, sizeof(*out));
    out->addr = (void*)addr;
    out->handle = (uint32_t)(slot + 1);
    out->size = (uint32_t)size;
    out->capacity = (uint32_t)size;
    out->rights = IPC_BUFFER_RW;
    out->map_refs = 1;
    return 0;
}

int ipc_buffer_pin(ipc_mem_t handle, ipc_dma_pin_t* out) {
    if(!out || handle == 0 || handle > LEGACY_DMA_SLOTS)
        return IPC_MSG_INVALID;
    unsigned slot = handle - 1;
    if(!legacy_dma[slot].addr)
        return IPC_MSG_INVALID;
    ewokos_addr_t phys = dma_phy_addr(legacy_dma[slot].addr);
    if(!phys)
        return IPC_MSG_INVALID;
    memset(out, 0, sizeof(*out));
    out->id = handle;
    out->generation = 0;
    out->phys = phys;
    out->size = legacy_dma[slot].size;
    return 0;
}

int ipc_buffer_unpin(ipc_dma_pin_t pin) {
    (void)pin;
    return 0;
}

int ipc_dma_begin(ipc_dma_pin_t pin) {
    (void)pin;
    return 0;
}

int ipc_dma_end(ipc_dma_pin_t pin) {
    (void)pin;
    return 0;
}

int ipc_buffer_free(ipc_mem_t handle) {
    if(handle == 0 || handle > LEGACY_DMA_SLOTS)
        return IPC_MSG_INVALID;
    unsigned slot = handle - 1;
    if(!legacy_dma[slot].addr)
        return IPC_MSG_INVALID;
    dma_free(legacy_dma[slot].addr);
    legacy_dma[slot].addr = 0;
    legacy_dma[slot].size = 0;
    return 0;
}
