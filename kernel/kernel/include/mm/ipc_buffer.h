#ifndef EWOK_KERNEL_IPC_BUFFER_H
#define EWOK_KERNEL_IPC_BUFFER_H

#include <kernel/proc.h>

/* Shared virtual window. All of these operations require kernel_lock. */
ewokos_addr_t dl_window_find(proc_space_t* space, uint32_t size);
bool ipc_buffer_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end);
int ipc_buffer_dispatch(proc_t* task, uint32_t op, uint32_t handle, ewokos_addr_t arg);
void ipc_buffer_release_all(proc_space_t* space);

#endif
