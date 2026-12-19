#ifndef KERNEL_RCU_H
#define KERNEL_RCU_H

#include <stdint.h>
#include <stdbool.h>
#include <sysinfo.h>

/*
 * RCU-lite: a classic (non-tree) read-copy-update for the EwokOS kernel.
 *
 * Read side: kernel paths that dereference an RCU-protected pointer run
 * with interrupts disabled (every syscall/IRQ entry does); they never
 * park and never write user memory inside the read section - the same
 * discipline as the svc query fastpath. No read-side lock exists.
 *
 * Quiescent states: a core reports a QS (rcu_qs_report) at every context
 * switch, every kernel->user return, and before entering idle. A core
 * executing user code or spinning on the kernel lock holds no kernel
 * reference, so its next report closes any grace period opened before.
 *
 * Grace period: call_rcu() stamps the head with a fresh global generation;
 * the head is freed once every active core has reported a QS at that
 * generation or later (rcu_advance(), driven by the 1Hz sweep). Cores that
 * lag (e.g. a tickless secondary running a user task) are kicked with an
 * IPI so their next kernel entry reports.
 *
 * Expedited rendezvous (rcu_expedite_begin/end): a stop-machine-lite used
 * by page compaction. The initiator (holding the kernel lock) flags the
 * rendezvous and IPIs every other core; each participant flushes its TLB,
 * acks, and parks at a safe point (IRQ entry before the kernel lock, or a
 * kernel->user return after it) until the initiator finishes. The initiator
 * drops the kernel lock while waiting so cores spinning on it can enter,
 * finish and reach their return-point park; it retakes the lock before
 * touching pages. Bounded by a timeout: on failure compaction degrades to
 * the old "no free run" answer, never corrupts.
 *
 * UP builds: no other core can hold a reference, so call_rcu() invokes the
 * callback immediately and the rendezvous is a no-op.
 */

#ifdef KERNEL_SMP
#define RCU_MAX_CORES MAX_CORE_NUM
#else
#define RCU_MAX_CORES 1
#endif

typedef struct st_rcu_head {
	struct st_rcu_head* next;
	void (*func)(struct st_rcu_head* head);
	uint32_t gp; /* generation snapshot taken at enqueue */
} rcu_head_t;

extern void rcu_init(void);
extern void call_rcu(rcu_head_t* head, void (*func)(rcu_head_t* head));
extern void rcu_advance(void);

#ifdef KERNEL_SMP

extern void rcu_qs_report(void);
extern void rcu_expedite_gate(uint32_t cid);
extern bool rcu_expedite_begin(void);
extern void rcu_expedite_end(void);

static inline void rcu_cpu_relax(void) {
#if defined(__aarch64__)
	__asm__ volatile("yield" ::: "memory");
#else
	__asm__ volatile("" ::: "memory");
#endif
}

#else

#define rcu_qs_report() do { } while(0)
#define rcu_expedite_gate(cid) do { (void)(cid); } while(0)
#define rcu_expedite_begin() true
#define rcu_expedite_end() do { } while(0)

#endif

/* Acquire/release publication helpers for RCU-protected pointers. */
#define rcu_dereference(p) __atomic_load_n(&(p), __ATOMIC_ACQUIRE)
#define rcu_assign_pointer(p, v) __atomic_store_n(&(p), (v), __ATOMIC_RELEASE)

#endif