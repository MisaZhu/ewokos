#ifndef KERNEL_POSIX_IPC_H
#define KERNEL_POSIX_IPC_H
#include <kernel/proc.h>
#include <posix_ipc.h>

int px_dispatch(proc_t* p, unsigned op, ewokos_addr_t arg);
int px_clone(proc_space_t* dst, proc_space_t* src);
void px_cleanup(proc_space_t* space);
void mailbox_changed(void);
#endif
