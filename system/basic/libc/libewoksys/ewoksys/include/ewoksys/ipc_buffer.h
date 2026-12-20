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

/* Explicit shared memory: dedicate the ENTIRE page-rounded buffer to this
 * service until unregister. Owner stays mapped. Offset and length describe
 * work, not access control. Synchronize concurrent users, do not modify
 * submitted input or consume output until reply. Never trust peer data
 * without taking a private snapshot first. Registration requires one view.
 * A busy unregister leaves the registration intact. Disconnect revokes
 * new submissions and drains delivered views before freeing the mapping. */
int ipc_region_register(ipc_conn_t conn, ipc_mem_t handle, uint32_t rights, ipc_region_t* out);
/* A narrower grant: both offset and length must be page-aligned. Only
 * these pages are mapped. Submit offsets are relative to the grant. */
int ipc_region_register_range(ipc_conn_t conn, ipc_mem_t handle, uint32_t rights,
                              uint32_t offset, uint32_t length, ipc_region_t* out);
int ipc_region_unregister(ipc_region_t region);
/* Set packet->rights to the exact registered rights. Uses the existing
 * packet reply/wait API and delivers a slice through ipc_borrow_view. */
int ipc_region_submit(ipc_conn_t conn, ipc_packet_t* packet, ipc_region_t region,
                      uint32_t offset, uint32_t length);
/* Synchronous submit and collect. On error, a nonzero env.reply means
 * the request was admitted and must never be resubmitted. */
int ipc_region_call(ipc_conn_t conn, ipc_packet_t* packet, ipc_region_t region,
                    uint32_t offset, uint32_t length);
int ipc_region_stats(ipc_region_stats_t* out);

/* Requires CAP_DMA with CAP_W. Only dedicated, physically contiguous,
 * noncached DMA buffers can be pinned. phys is a CPU physical address,
 * never an IOVA. Pin alone is a CPU lease. Before publishing addresses
 * to a device, acquire a device hold, including for synchronous I/O:
 * the driver may die before observing completion. */
int ipc_buffer_alloc_dma(size_t size, ipc_buffer_t* out);
int ipc_buffer_pin(ipc_mem_t handle, ipc_dma_pin_t* out);
int ipc_buffer_unpin(ipc_dma_pin_t pin);
/* One device hold per pin, normally for a queue's entire lifetime. End
 * only after confirmed completion/reset. Driver death without end leaves
 * the run quarantined until reboot. Both active and quarantined runs
 * consume the global device budget. */
int ipc_dma_begin(ipc_dma_pin_t pin);
int ipc_dma_end(ipc_dma_pin_t pin);
int ipc_dma_stats(ipc_dma_stats_t* out);

#ifdef __cplusplus
}
#endif
#endif
