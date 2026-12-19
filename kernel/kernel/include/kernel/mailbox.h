#ifndef EWOK_KERNEL_MAILBOX_H
#define EWOK_KERNEL_MAILBOX_H
#include <kernel/proc.h>

#if defined(__aarch64__) && defined(KERNEL_SMP)
bool mailbox_try_shard(context_t* ctx, uint32_t op, uint32_t id, ewokos_addr_t arg,
                       uint64_t start, bool metered);
#endif
void mailbox_syscall(context_t* ctx, uint32_t op, uint32_t handle, ewokos_addr_t arg);
static inline uint64_t mailbox_clock(void) {
#ifdef __aarch64__
    uint64_t t;
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(t) :: "memory");
    return t;
#else
    return 0;
#endif
}
/* Donations are AArch64-only. Keep raw ticks until settlement so
 * sub-microsecond service intervals survive context switches. */
static inline uint64_t mailbox_budget_hz(void) {
#ifdef __aarch64__
    uint64_t hz;
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
    if(hz) return hz;
#endif
    return 1000000;
}
static inline uint64_t mailbox_spent(const struct mailbox_call* t,
                                      uint64_t delta, uint64_t hz) {
    /* At most 10 ms of credit. Saturate before multiplying a long stall. */
    return delta >= hz ? (uint64_t)t->remaining_us * hz :
                         delta * 1000000 + t->fraction;
}
ipc_core_stats_t* mailbox_core(unsigned core);
void mailbox_trace(unsigned core, unsigned stage, uint64_t start, uint64_t end);
bool mailbox_budget_active(void);
void mailbox_tick(uint64_t now);
void mailbox_cleanup(proc_t* task, bool whole_space);
#endif
