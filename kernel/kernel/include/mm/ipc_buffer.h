#ifndef EWOK_KERNEL_IPC_BUFFER_H
#define EWOK_KERNEL_IPC_BUFFER_H

#include <kernel/proc.h>
#include <ipc_msg.h>

/* Shared virtual window. All of these operations require kernel_lock. */
ewokos_addr_t dl_window_find(proc_space_t* space, uint32_t size);
bool ipc_buffer_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end);
int ipc_buffer_dispatch(proc_t* task, uint32_t op, uint32_t handle, ewokos_addr_t arg);
void ipc_buffer_release_all(proc_space_t* space);

int ipc_loan_begin(proc_space_t* owner, ipc_message_t* msg, ewokos_addr_t request, uint32_t request_size,
        struct ipc_mem_object** loan);
int ipc_loan_deliver(struct ipc_mem_object* loan, proc_space_t* peer, ipc_message_t* msg);
int ipc_move_deliver(struct ipc_mem_object** pending, proc_space_t* peer, ipc_message_t* msg);
int ipc_loan_end(struct ipc_mem_object** loan);

#endif
