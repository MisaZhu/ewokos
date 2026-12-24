#include <ewoksys/ipc_buffer.h>
#include <ewoksys/ipc_msg.h>
#include <ewoksys/syscall.h>
#include <ewoksys/dma.h>
#include <string.h>
#include "ipc_user.h"

static int buffer_request(uint32_t op, uint32_t arg, uint32_t rights, ipc_buffer_t* out) {
    if(!out)
        return IPC_MSG_INVALID;
    if(op == EWOK_MB_BUFFER_ALLOC)
        return mbx_user_buffer_alloc(arg, out);
    if(op == EWOK_MB_BUFFER_INFO)
        return mbx_user_buffer_info(arg, out);
    if(op == EWOK_MB_BUFFER_MAP) {
        int rc = mbx_user_buffer_info(arg, out);
        if(rc == 0 && rights && (rights & ~out->rights))
            rc = IPC_MSG_DENIED;
        else if(rc == 0)
            out->rights = rights ? rights : out->rights;
        return rc;
    }
    return IPC_MSG_DENIED;
}

int ipc_buffer_alloc(size_t size, ipc_buffer_t* out) {
    if(!size || size > IPC_BUFFER_MAX_SIZE)
        return IPC_MSG_INVALID;
    return buffer_request(EWOK_MB_BUFFER_ALLOC, (uint32_t)size, 0, out);
}

int ipc_buffer_map(ipc_mem_t handle, uint32_t rights, ipc_buffer_t* out) {
    return buffer_request(EWOK_MB_BUFFER_MAP, handle, rights, out);
}

int ipc_buffer_info(ipc_mem_t handle, ipc_buffer_t* out) {
    return buffer_request(EWOK_MB_BUFFER_INFO, handle, 0, out);
}

int ipc_buffer_unmap(ipc_mem_t handle) {
    return (int)syscall2(SYS_IPC_MSG, EWOK_MB_BUFFER_UNMAP, handle);
}

#define LEGACY_DMA_SLOTS 16
static struct {
    ewokos_addr_t addr;
    uint32_t size;
} legacy_dma[LEGACY_DMA_SLOTS];

int ipc_buffer_free(ipc_mem_t handle) {
    if(handle >= 1 && handle <= LEGACY_DMA_SLOTS && legacy_dma[handle-1].addr) {
        dma_free(legacy_dma[handle-1].addr);
        legacy_dma[handle-1].addr = 0;
        legacy_dma[handle-1].size = 0;
        return 0;
    }
    return mbx_user_buffer_free(handle);
}

static int register_region(ipc_conn_t conn, ipc_mem_t handle, uint32_t rights,
                           uint32_t offset, uint32_t length, ipc_region_t* out) {
    if(!out) return IPC_MSG_INVALID;
    ipc_region_request_t req = {.handle=handle, .rights=rights, .offset=offset, .length=length};
    int rc = (int)syscall3(SYS_IPC_MSG, EWOK_MB_REGION_REGISTER, conn, (ewokos_addr_t)&req);
    if(!rc) *out = req.region;
    return rc;
}

int ipc_region_register(ipc_conn_t conn, ipc_mem_t handle, uint32_t rights, ipc_region_t* out) {
    return register_region(conn, handle, rights, 0, 0, out);
}

int ipc_region_register_range(ipc_conn_t conn, ipc_mem_t handle, uint32_t rights,
                              uint32_t offset, uint32_t length, ipc_region_t* out) {
    if(!length) return IPC_MSG_INVALID;
    return register_region(conn, handle, rights, offset, length, out);
}

int ipc_region_unregister(ipc_region_t region) {
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_REGION_UNREGISTER, region.id, region.generation);
}

static int region_request(uint32_t op, ipc_conn_t conn, ipc_packet_t* packet,
                          ipc_region_t region, uint32_t offset, uint32_t length) {
    if(!packet || packet->handle) return IPC_MSG_INVALID;
    packet->env.msg.args[0] = region.id;
    packet->env.msg.args[1] = region.generation;
    packet->env.msg.args[2] = offset;
    packet->env.msg.args[3] = length;
    return (int)syscall3(SYS_IPC_MSG, op, conn, (ewokos_addr_t)packet);
}

int ipc_region_submit(ipc_conn_t conn, ipc_packet_t* packet, ipc_region_t region,
                      uint32_t offset, uint32_t length) {
    return region_request(EWOK_MB_REGION_SUBMIT, conn, packet, region, offset, length);
}

int ipc_region_call(ipc_conn_t conn, ipc_packet_t* packet, ipc_region_t region,
                    uint32_t offset, uint32_t length) {
    if(!packet) return IPC_MSG_INVALID;
    packet->env.reply = 0;
    int rc = region_request(EWOK_MB_REGION_CALL, conn, packet, region, offset, length);
    return rc ? rc : ipc_packet_wait(packet);
}

int ipc_region_stats(ipc_region_stats_t* out) {
    if(!out) return IPC_MSG_INVALID;
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_REGION_STATS, 0, (ewokos_addr_t)out);
}

int ipc_buffer_alloc_dma(size_t size, ipc_buffer_t* out) {
    if(!out || !size || size > IPC_BUFFER_MAX_SIZE) return IPC_MSG_INVALID;
    int slot = -1;
    for(int i = 0; i < LEGACY_DMA_SLOTS; i++) {
        if(!legacy_dma[i].addr) { slot = i; break; }
    }
    if(slot < 0) return IPC_MSG_LIMIT;
    ewokos_addr_t addr = dma_alloc((uint32_t)size);
    if(!addr) return IPC_MSG_NOMEM;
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
    if(!out || handle < 1 || handle > LEGACY_DMA_SLOTS) return IPC_MSG_INVALID;
    unsigned slot = handle - 1;
    if(!legacy_dma[slot].addr) return IPC_MSG_INVALID;
    ewokos_addr_t phys = dma_phy_addr(legacy_dma[slot].addr);
    if(!phys) return IPC_MSG_INVALID;
    memset(out, 0, sizeof(*out));
    out->id = handle;
    out->generation = 0;
    out->phys = phys;
    out->size = legacy_dma[slot].size;
    return 0;
}

int ipc_buffer_unpin(ipc_dma_pin_t pin) { (void)pin; return 0; }
int ipc_dma_begin(ipc_dma_pin_t pin) { (void)pin; return 0; }
int ipc_dma_end(ipc_dma_pin_t pin) { (void)pin; return 0; }

int ipc_dma_stats(ipc_dma_stats_t* out) {
    if(!out) return IPC_MSG_INVALID;
    return (int)syscall3(SYS_IPC_MSG, EWOK_MB_DMA_STATS, 0, (ewokos_addr_t)out);
}
