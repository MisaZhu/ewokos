#include <ewoksys/ipc_buffer.h>
#include <ewoksys/syscall.h>

static int buffer_request(uint32_t op, uint32_t arg, uint32_t rights, ipc_buffer_t* out) {
    if(!out)
        return IPC_MSG_INVALID;
    ipc_buffer_t info = {.rights = rights};
    int rc = (int)syscall3(SYS_IPC_MSG, op, arg, (ewokos_addr_t)&info);
    if(rc == 0)
        *out = info;
    return rc;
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

int ipc_buffer_free(ipc_mem_t handle) {
    return (int)syscall2(SYS_IPC_MSG, EWOK_MB_BUFFER_FREE, handle);
}
