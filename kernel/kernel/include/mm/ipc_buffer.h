#ifndef EWOK_KERNEL_IPC_BUFFER_H
#define EWOK_KERNEL_IPC_BUFFER_H

#include <kernel/proc.h>
#include <ipc_msg.h>

/* Shared virtual window. All of these operations require kernel_lock. */
ewokos_addr_t dl_window_find(proc_space_t* space, uint32_t size);
bool ipc_buffer_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end);
int ipc_buffer_dispatch(proc_t* task, uint32_t op, uint32_t handle, ewokos_addr_t arg);
void ipc_buffer_release_all(proc_space_t* space);

bool ipc_region_matches(const struct ipc_mem_object* loan, ipc_conn_t conn);
void ipc_region_revoke(proc_space_t* owner, ipc_conn_t conn);
int ipc_region_begin(proc_space_t* owner, ipc_conn_t conn, ipc_message_t* msg,
        uint32_t rights, struct ipc_mem_object** loan);
/* An async device must acquire its own hold under kernel_lock before
 * programming hardware and dma_unpin(phys) only after quiescing it. */
int ipc_dma_hold(proc_t* task, ipc_dma_pin_t pin, ewokos_addr_t* phys);

int ipc_loan_begin(proc_space_t* owner, ipc_message_t* msg, ewokos_addr_t request, uint32_t request_size,
        struct ipc_mem_object** loan);
int ipc_loan_deliver(struct ipc_mem_object* loan, proc_space_t* peer, ipc_message_t* msg);
int ipc_move_deliver(struct ipc_mem_object** pending, proc_space_t* peer, ipc_message_t* msg);
int ipc_loan_end(struct ipc_mem_object** loan);

struct ipc_mem_object* ipc_shared_new(unsigned size);
void ipc_shared_trim(void);
void ipc_shared_free(struct ipc_mem_object* o);
ewokos_addr_t ipc_shared_map(struct ipc_mem_object* o, proc_space_t* space, unsigned rights);
void ipc_shared_unmap(struct ipc_mem_object* o, proc_space_t* space, ewokos_addr_t base);
struct ipc_mem_object* ipc_shared_detach(proc_space_t* space, ipc_mem_t handle,
        unsigned size, ewokos_addr_t arg, unsigned arg_size);
int ipc_shared_adopt(struct ipc_mem_object* o, proc_space_t* space, ipc_buffer_t* info);
void ipc_shared_io(struct ipc_mem_object* o, unsigned pos,
                   void* data, unsigned n, bool writing);

#endif
