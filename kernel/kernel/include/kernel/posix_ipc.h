#ifndef KERNEL_POSIX_IPC_H
#define KERNEL_POSIX_IPC_H
#include <kernel/proc.h>
#include <posix_ipc.h>

int px_dispatch(proc_t* p, unsigned op, ewokos_addr_t arg);
int px_clone(proc_space_t* dst, proc_space_t* src);
bool px_overlaps(const proc_space_t* space, ewokos_addr_t start, ewokos_addr_t end);
void px_cleanup(proc_space_t* space);
uint32_t px_object_id(proc_space_t* space, int handle);
void mailbox_event(unsigned type, uint64_t id, unsigned events, proc_space_t* scope);
extern ipc_transport_stats_t px_stats;
#endif
