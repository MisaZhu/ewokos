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

inline void kernel_lock_init(void) {
    _spin = _klock = 0;
    _klock_owner = -1;
}

inline int32_t kernel_lock_check(void) {
    return (_klock != 0 && _klock_owner == (int32_t)get_core_id()) ? 1 : 0;
}

inline void kernel_lock(void) {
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
    _klock_owner = (int32_t)self;
#else
    _klock_owner = (int32_t)get_core_id();
#endif
    _klock = 1;
}

inline void kernel_unlock(void) {
    _klock = 0;
    _klock_owner = -1;
    mcore_unlock(&_spin);
}
#endif

inline void halt(void) {
    while(1) {
        wfi();
    }
}
