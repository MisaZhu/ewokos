#include <kernel/rcu.h>
#include <kernel/core.h>
#include <kernel/system.h>
#include <dev/timer.h>
#include <kprintf.h>
#include <stddef.h>

/*
 * RCU-lite core. See <kernel/rcu.h> for the contract.
 *
 * All list operations run in interrupt-disabled kernel context (funeral,
 * kev_pop, the 1Hz sweep), so the pending list needs only the SMP spinlock,
 * not an IRQ-save variant. Callbacks are invoked outside the list lock but
 * still under the kernel lock of the sweeping core.
 */

static rcu_head_t* _rcu_pending = NULL;
static uint32_t _rcu_gp = 0;

#ifdef KERNEL_SMP
static int32_t _rcu_lock = 0;

#define RCU_EXPEDITE_TIMEOUT_USEC 100000

/*
 * ack[] carries the generation stamp of the rendezvous a core acked, not a
 * bare 0/1 flag. Between two back-to-back quanta the initiator calls
 * end() then begin() again; a participant still parked in the previous
 * gate call must not be mistaken for an ack of the new rendezvous, and a
 * new rendezvous must never strand it in the old park loop. Bumping gen
 * releases every stale park (the loop below rechecks it) and invalidates
 * every stale ack (begin waits for ack[c] == gen), so no ack zeroing and
 * no drain wait in end() are needed.
 */
static struct {
	volatile uint32_t active;
	volatile uint32_t gen;
	uint32_t initiator;
	volatile uint32_t ack[RCU_MAX_CORES];
} _rcu_expedite;
#endif

void rcu_init(void) {
	_rcu_pending = NULL;
	_rcu_gp = 0;
#ifdef KERNEL_SMP
	_rcu_lock = 0;
	_rcu_expedite.active = 0;
	_rcu_expedite.gen = 0;
	_rcu_expedite.initiator = 0;
	for(uint32_t i = 0; i < RCU_MAX_CORES; i++) {
		_rcu_expedite.ack[i] = 0;
		_cpu_cores[i].rcu_gp_seen = 0;
	}
#endif
}

void call_rcu(rcu_head_t* head, void (*func)(rcu_head_t* head)) {
	if(head == NULL || func == NULL)
		return;
	head->func = func;
#ifndef KERNEL_SMP
	/* UP: no other core can hold a reference and every reader runs with
	 * interrupts disabled, so the caller's context is already quiescent. */
	func(head);
#else
	/* Fresh generation per enqueue: a core stamping rcu_gp_seen >= gp must
	 * have read _rcu_gp after this bump, i.e. passed a QS after enqueue.
	 * The bump rides the list lock: an atomic RMW builtin would lower to an
	 * out-of-line libgcc helper (e.g. __aarch64_ldadd4_acq_rel without LSE)
	 * the freestanding kernel does not link. Plain loads/stores stay inline. */
	mcore_lock(&_rcu_lock);
	head->gp = __atomic_load_n(&_rcu_gp, __ATOMIC_RELAXED) + 1;
	__atomic_store_n(&_rcu_gp, head->gp, __ATOMIC_RELEASE);
	head->next = _rcu_pending;
	_rcu_pending = head;
	mcore_unlock(&_rcu_lock);
#endif
}

#ifdef KERNEL_SMP
void rcu_qs_report(void) {
	uint32_t cid = get_core_id();
	uint32_t gp = __atomic_load_n(&_rcu_gp, __ATOMIC_ACQUIRE);
	__atomic_store_n(&_cpu_cores[cid].rcu_gp_seen, gp, __ATOMIC_RELEASE);
}

/* Wrap-safe "seen at or after gp". */
static inline bool rcu_gp_elapsed(uint32_t seen, uint32_t gp) {
	return (int32_t)(seen - gp) >= 0;
}
#endif

void rcu_advance(void) {
#ifdef KERNEL_SMP
	rcu_head_t* done = NULL;
	uint32_t newest = 0;
	int any = 0;

	mcore_lock(&_rcu_lock);
	rcu_head_t** pp = &_rcu_pending;
	while(*pp != NULL) {
		rcu_head_t* h = *pp;
		bool elapsed = true;
		for(uint32_t c = 0; c < RCU_MAX_CORES; c++) {
			if(!_cpu_cores[c].actived)
				continue;
			uint32_t seen = __atomic_load_n(&_cpu_cores[c].rcu_gp_seen,
					__ATOMIC_ACQUIRE);
			if(!rcu_gp_elapsed(seen, h->gp)) {
				elapsed = false;
				break;
			}
		}
		if(elapsed) {
			*pp = h->next;
			h->next = done;
			done = h;
		}
		else {
			if(!any || (int32_t)(h->gp - newest) > 0)
				newest = h->gp;
			any = 1;
			pp = &h->next;
		}
	}
	mcore_unlock(&_rcu_lock);

	/* A tickless secondary running a user task reports only at its next
	 * kernel entry; the IPI forces one so the grace period cannot stall
	 * behind an idle-in-userspace core. */
	if(any) {
		uint32_t me = get_core_id();
		for(uint32_t c = 0; c < RCU_MAX_CORES; c++) {
			if(!_cpu_cores[c].actived || c == me)
				continue;
			uint32_t seen = __atomic_load_n(&_cpu_cores[c].rcu_gp_seen,
					__ATOMIC_ACQUIRE);
			if(!rcu_gp_elapsed(seen, newest))
				ipi_send(c);
		}
	}

	while(done != NULL) {
		rcu_head_t* h = done;
		done = h->next;
		h->func(h);
	}
#endif
}

#ifdef KERNEL_SMP
/*
 * Expedited rendezvous participant. Called at every safe park point (IRQ
 * entry before the kernel lock, kernel->user return after it, idle entry)
 * while a compaction initiator holds the rendezvous open. The interrupted
 * context is either user code or interrupt-enabled kernel code that by the
 * read-side discipline holds no RCU reference, so reporting a QS here is
 * always sound.
 */
void rcu_expedite_gate(uint32_t cid) {
	if(!_rcu_expedite.active || cid == _rcu_expedite.initiator)
		return;

	uint32_t gen = __atomic_load_n(&_rcu_expedite.gen, __ATOMIC_ACQUIRE);
	rcu_qs_report();
	/* Local-only flush: a broadcast flush_tlb() on riscv waits for a
	 * remote SBI fence the parked harts could never answer. */
	flush_tlb_local();
	__atomic_store_n(&_rcu_expedite.ack[cid], gen, __ATOMIC_RELEASE);
	/* Recheck gen as well as active: the next quantum may already have
	 * opened a new rendezvous; leave this stale park so the next gate
	 * call can ack the new generation. */
	while(_rcu_expedite.active &&
			__atomic_load_n(&_rcu_expedite.gen, __ATOMIC_ACQUIRE) == gen)
		rcu_cpu_relax();
	/* The initiator retargeted PTEs while we parked: drop anything a
	 * speculative walk may have cached before resuming. */
	flush_tlb_local();
	__sync_synchronize();
}

bool rcu_expedite_begin(void) {
	uint32_t me = get_core_id();
	if(_rcu_expedite.active)
		return false; /* another rendezvous in flight: degrade gracefully */

	_rcu_expedite.initiator = me;
	/* New generation: stale acks from a previous rendezvous no longer
	 * match, and cores still parked in its gate loop leave it. */
	uint32_t gen = _rcu_expedite.gen + 1;
	_rcu_expedite.gen = gen;
	__sync_synchronize();
	_rcu_expedite.active = 1;
	__sync_synchronize();

	for(uint32_t c = 0; c < RCU_MAX_CORES; c++) {
		if(_cpu_cores[c].actived && c != me)
			ipi_send(c);
	}

	/*
	 * Drop the kernel lock while waiting. A core spinning on it entered
	 * its trap with interrupts disabled and cannot take the IPI until it
	 * acquires the lock; letting it in, finish and reach its return-point
	 * park is the only way to collect its ack. Nothing touches pages until
	 * every core has acked and the lock is retaken, and a core that starts
	 * its own compaction meanwhile is refused by the active check above.
	 * The hold-site tag rides along so SYS_KLOCK_STATS still attributes
	 * the post-wait hold to the initiating syscall.
	 */
	uint32_t site = kernel_lock_site_get();
	kernel_unlock();
	uint64_t start = timer_read_sys_usec();
	bool ok = true;
	for(;;) {
		bool all = true;
		for(uint32_t c = 0; c < RCU_MAX_CORES; c++) {
			if(!_cpu_cores[c].actived || c == me)
				continue;
			if(__atomic_load_n(&_rcu_expedite.ack[c], __ATOMIC_ACQUIRE) != gen) {
				all = false;
				break;
			}
		}
		if(all)
			break;
		if(timer_read_sys_usec() - start > RCU_EXPEDITE_TIMEOUT_USEC) {
			ok = false;
			break;
		}
		rcu_cpu_relax();
	}
	kernel_lock();
	kernel_lock_site(site);

	if(!ok) {
		printf("rcu: expedite rendezvous timeout, compaction declined\n");
		_rcu_expedite.active = 0;
		__sync_synchronize();
	}
	return ok;
}

void rcu_expedite_end(void) {
	_rcu_expedite.active = 0;
	__sync_synchronize();
}
#endif