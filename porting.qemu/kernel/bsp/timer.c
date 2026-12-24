#include <mm/mmu.h>
#include <kernel/hw_info.h>
#include <kernel/kernel.h>
#include <dev/timer.h>
#include <kernel/irq.h>
#include <kernel/core.h>
#include <kprintf.h>

static inline void enable_cntv(void) {
#if __arm__
    __asm__ volatile ("mcr p15, 0, %0, c14, c3, 1" :: "r"(1));
#elif __aarch64__
     __asm__ volatile("msr CNTV_CTL_EL0, %0":: "r"(1):  "memory");
#endif

}

static inline uint32_t disable_cntv(void) {
#if __arm__
    __asm__ volatile("mcr p15, 0, %0, c14, C3, 1" :: "r" (0));
#elif __aarch64__
     __asm__ volatile("msr CNTV_CTL_EL0, %0":: "r"(0):  "memory");
#endif
}

static inline uint32_t read_cntfrq(void) {
#if __arm__
  uint32_t val;
  __asm__ volatile ("mrc p15, 0, %0, c14, c0, 0" : "=r"(val) );
#elif __aarch64__
  uint64_t val;
  __asm__ volatile("mrs %0, CNTFRQ_EL0" : "=r" (val) : : "memory");
#endif
  return val;
}

static inline uint64_t  read_cntvct(void) {
    uint64_t val;
#if __arm__
    __asm__ volatile("mrrc p15, 1, %Q0, %R0, c14" : "=r" (val));
#elif __aarch64__
   __asm__ volatile("mrs %0, CNTVCT_EL0" : "=r" (val) : : "memory");
#endif
    return val;
}

static inline void write_cntv_tval(uint32_t tval) {
#if __arm__
    __asm__ volatile ("mcr p15, 0, %0, c14, c3, 0" :: "r"(tval));
#elif __aarch64__
    __asm__ volatile("msr CNTV_TVAL_EL0, %0" : : "r" (tval) : "memory");
#endif
}

static uint32_t _cntv_step;
static uint32_t _cntv_us_div;

/* CPU 0 owns all software deadlines. Idle secondaries only need a
 * watchdog tick in case a wake IPI goes missing. Keep it bounded and
 * return to the normal quantum on the next non-idle interrupt. */
static bool deferred[CPU_MAX_CORES];

void irq_idle_timer_ack(void) {
    unsigned core = get_core_id();
    uint32_t limit = _cntv_us_div * 8000u;
    uint32_t interval = _cntv_step;
    if(interval && interval < limit) {
        interval = interval > limit / 8 ? limit : interval * 8;
        deferred[core] = true;
    }
    write_cntv_tval(interval);
}

void irq_idle_timer_restore(void) {
    unsigned core = get_core_id();
    if(deferred[core]) {
        deferred[core] = false;
        write_cntv_tval(_cntv_step);
    }
}

void timer_init(void){
    _cntv_us_div = read_cntfrq()/1000000;
    enable_cntv();
}

void timer_clear_interrupt(uint32_t id) {
    (void)id;
    write_cntv_tval(_cntv_step);	
}

void timer_set_interval(uint32_t id, uint32_t times_per_sec){
    (void)id;
    disable_cntv();
    _cntv_step = read_cntfrq() / times_per_sec;
    _cntv_us_div = read_cntfrq()/1000000;
    timer_clear_interrupt(id);
    enable_cntv();
}

uint64_t timer_read_sys_usec(void) { //read usec
    return (read_cntvct()/_cntv_us_div);
}
