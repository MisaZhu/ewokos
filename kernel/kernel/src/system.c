#include <kernel/system.h>
#include <kernel/core.h>
#include <kernel/hw_info.h>
#include <dev/timer.h>
#include <mm/mmudef.h>

/*
 * Platform-independent helpers only. Every cache / TLB / address-space
 * maintenance primitive (flush_tlb*, dcache_*, invalidate_*cache*,
 * set_translation_table_base*, wfi, ...) is implemented per-architecture under
 * kernel/platform/<arch>/arch/<ver>/system_arch.c so this shared file carries
 * no per-arch conditional compilation. The range helper defaults to the
 * established per-page primitive; architectures may override it to batch
 * barriers without changing their invalidation/cache-coherency semantics.
 */

void __attribute__((weak)) flush_tlb_range(ewokos_addr_t start, uint32_t pages) {
    for(uint32_t i = 0; i < pages; i++, start += PAGE_SIZE)
        flush_tlb_addr(start);
}

/* Invalidate-only D-cache range. Arch overrides with a true DC IVAC walk;
 * the default falls back to clean+invalidate (correct on coherent-DMA arches
 * where this path is not exercised for device-written buffers). */
void __attribute__((weak)) dcache_inval_range(const void* start, uint32_t size) {
    dcache_flush_range(start, size);
}

void __attribute__((optimize("O0"))) _delay(uint32_t count) {
    while(count > 0) {
        count--;
    }
}

void _delay_usec(uint64_t count) {
    uint64_t s = timer_read_sys_usec();
    uint64_t t = s + count;
    while(s < t) {
        s = timer_read_sys_usec();
    }
}

inline void _delay_msec(uint32_t count) {
    _delay_usec(count*1000);
}

inline void set_vector_table(ewokos_addr_t vector) {
    __set_vector_table(vector);
}

#ifdef KERNEL_SMP
static int32_t _spin = 0;
static int32_t _klock = 0;
static int32_t _klock_owner = -1;

#ifdef __aarch64__
/* IRQs disabled, at most one transient reader per CPU. The existing writer
 * spin word closes admission. The lock's dmb ish after stxr pairs with the
 * reader's store/load barrier: the writer sees the pin or the reader sees
 * a closed gate. Never enter kernel_lock (including via a user fault) while
 * pinned. Readers on different CPUs do not share a counter cache line. */
static struct { unsigned active; } __attribute__((aligned(64))) pins[CPU_MAX_CORES];

void kernel_unpin(unsigned core) {
    __atomic_store_n(&pins[core].active, 0, __ATOMIC_RELEASE);
}

int kernel_try_pin(unsigned core) {
    if(core >= CPU_MAX_CORES || core >= _sys_info.cores ||
            __atomic_load_n(&_spin, __ATOMIC_RELAXED)) return 0;
    __atomic_store_n(&pins[core].active, 1, __ATOMIC_RELAXED);
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
    if(!__atomic_load_n(&_spin, __ATOMIC_ACQUIRE)) return 1;
    kernel_unpin(core);
    return 0;
}
#endif
/*
 * BKL observability (SYS_KLOCK_STATS). Every counter below is written only
 * while _spin is held by the updating core (kernel_lock after mcore_lock,
 * kernel_unlock before mcore_unlock), so plain increments are race-free and
 * no atomic RMW builtin is needed (freestanding link, no libgcc helpers).
 * _klock_start is per-core: lock/unlock are non-recursive and always paired
 * on the same core. Cost is two counter reads plus a few adds per pair.
 */
static uint64_t _klock_acquires = 0;
static uint64_t _klock_contended = 0;
static uint64_t _klock_wait_usec = 0;
static uint64_t _klock_hold_usec = 0;
static uint64_t _klock_hold_max_usec = 0;
static uint64_t _klock_hold_max_site = 0;
static uint32_t _klock_hist[KLOCK_HIST_BUCKETS];
static uint64_t _klock_start[MAX_CORE_NUM];
static uint32_t _klock_site[MAX_CORE_NUM];

inline void kernel_lock_init(void) {
    _spin = _klock = 0;
    _klock_owner = -1;
}

inline int32_t kernel_lock_check(void) {
    return (_klock != 0 && _klock_owner == (int32_t)get_core_id()) ? 1 : 0;
}

inline void kernel_lock(void) {
    uint64_t t0 = timer_read_sys_usec();
    mcore_lock(&_spin);
#ifdef __aarch64__
    unsigned self = get_core_id();
    /* Boot fixes the online CPU range before any task can pin it. */
    unsigned count = _sys_info.cores < CPU_MAX_CORES ? _sys_info.cores : CPU_MAX_CORES;
    for(unsigned i=0; i<count; i++) {
        if(i == self) continue;
        while(__atomic_load_n(&pins[i].active, __ATOMIC_ACQUIRE))
            __asm__ volatile("yield");
    }
#endif
    uint64_t t1 = timer_read_sys_usec();
    _klock_acquires++;
    if(t1 - t0 >= 1) {
        _klock_contended++;
        _klock_wait_usec += t1 - t0;
    }
    _klock_start[get_core_id()] = t1;
    _klock_site[get_core_id()] = SYS_CALL_NUM; /* IRQ/other until svc tags it */
    _klock_owner = (int32_t)get_core_id();
    _klock = 1;
}

/* Tag the current hold with its syscall number (svc slow path only; IRQ and
 * abort entries keep the SYS_CALL_NUM default). Called under the lock. */
inline void kernel_lock_site(uint32_t site) {
    _klock_site[get_core_id()] = site;
}

/* Current core's hold tag, so a deliberate unlock/lock pair (rendezvous
 * wait, compaction quantum yield) can restore it across the gap. */
inline uint32_t kernel_lock_site_get(void) {
    return _klock_site[get_core_id()];
}

inline void kernel_unlock(void) {
    uint64_t hold = timer_read_sys_usec() - _klock_start[get_core_id()];
    _klock_hold_usec += hold;
    if(hold > _klock_hold_max_usec) {
        _klock_hold_max_usec = hold;
        _klock_hold_max_site = _klock_site[get_core_id()];
    }
    /* log2-usec bucket without __builtin_clz (libgcc helper on some targets) */
    uint32_t b = 0;
    uint64_t v = hold;
    while(v >= 1 && b < KLOCK_HIST_BUCKETS - 1) {
        v >>= 1;
        b++;
    }
    _klock_hist[b]++;
    _klock = 0;
    _klock_owner = -1;
    mcore_unlock(&_spin);
}

void kernel_lock_stats(klock_stats_t* out, int reset) {
    out->acquires = _klock_acquires;
    out->contended = _klock_contended;
    out->wait_usec = _klock_wait_usec;
    out->hold_usec = _klock_hold_usec;
    out->hold_max_usec = _klock_hold_max_usec;
    out->hold_max_site = _klock_hold_max_site;
    for(uint32_t i = 0; i < KLOCK_HIST_BUCKETS; i++)
        out->hist[i] = _klock_hist[i];
    if(reset) {
        _klock_acquires = _klock_contended = 0;
        _klock_wait_usec = _klock_hold_usec = _klock_hold_max_usec = 0;
        _klock_hold_max_site = 0;
        for(uint32_t i = 0; i < KLOCK_HIST_BUCKETS; i++)
            _klock_hist[i] = 0;
    }
}
#endif

inline void halt(void) {
    while(1) {
        wfi();
    }
}
