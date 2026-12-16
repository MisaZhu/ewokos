#ifndef EWOKSYS_IPC_BUFFER_H
#define EWOKSYS_IPC_BUFFER_H
#include <ipc_msg.h>
#include <stddef.h>
#ifdef __cplusplus
extern "C" {
#endif

/* Alloc returns a zeroed, read/write mapping with one view reference.
 * Handles are local to the address space. A descriptor is a snapshot;
 * copying it does not acquire a reference. */
int ipc_buffer_alloc(size_t size, ipc_buffer_t* out);
/* Only IPC_BUFFER_READ and IPC_BUFFER_RW are valid. A new protection
 * requires unmapping all existing views of the object first. */
int ipc_buffer_map(ipc_mem_t handle, uint32_t rights, ipc_buffer_t* out);
int ipc_buffer_info(ipc_mem_t handle, ipc_buffer_t* out);
int ipc_buffer_unmap(ipc_mem_t handle);
/* Also removes a single remaining view. Returns IPC_MSG_BUSY if shared. */
int ipc_buffer_free(ipc_mem_t handle);

#ifdef __cplusplus
}
#endif
#endif
