#ifndef EWOK_KERNEL_MAILBOX_H
#define EWOK_KERNEL_MAILBOX_H
#include <kernel/proc.h>

void mailbox_syscall(context_t* ctx, uint32_t op, uint32_t handle, ewokos_addr_t arg);
void mailbox_tick(uint64_t now);
void mailbox_cleanup(proc_t* task, bool whole_space);
#endif
