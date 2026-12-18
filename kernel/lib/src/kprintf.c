#include "kprintf.h"
#include "vprintf.h"
#include "dev/uart.h"
#include "kstring.h"
#include "kernel/system.h"
#include "kernel/kernel.h"
#include <kernel/core.h>
#include <stddef.h>

static int32_t _kout_spin = 0;
static volatile int32_t _kout_owner = -1;
static char _kout_log[KOUT_LOG_CAPACITY];
static uint32_t _kout_log_head = 0;
static uint32_t _kout_log_count = 0;

/* Called with the output lock held and interrupts disabled. */
static void kout_log_append(const char *s, uint32_t len) {
    uint32_t size = len < KOUT_LOG_CAPACITY ? len : KOUT_LOG_CAPACITY;
    s += len - size;
    uint32_t first = KOUT_LOG_CAPACITY - _kout_log_head;
    if(first > size)
        first = size;
    memcpy(_kout_log + _kout_log_head, s, first);
    if(size > first)
        memcpy(_kout_log, s + first, size - first);
    _kout_log_head = (_kout_log_head + size) % KOUT_LOG_CAPACITY;
    _kout_log_count += size;
    if(_kout_log_count > KOUT_LOG_CAPACITY)
        _kout_log_count = KOUT_LOG_CAPACITY;
}

void kout(const char* s, uint32_t len) {
    if(s == NULL || len == 0)
        return;

    uint32_t irq_state = __int_off();
#ifdef KERNEL_SMP
    /* Reentrant-safe: a core that faults inside printf already holds the lock;
     * the fault handler's printf must not spin on its own lock. */
    int32_t self = (int32_t)get_core_id();
    int nested = (_kout_owner == self);
    if(!nested) {
        mcore_lock(&_kout_spin);
        _kout_owner = self;
    }
#endif
    kout_log_append(s, len);
    uart_write(s, len);
#ifdef KERNEL_SMP
    if(!nested) {
        _kout_owner = -1;
        mcore_unlock(&_kout_spin);
    }
#endif
    __int_on(irq_state);
}

uint32_t kout_log_read(char *data, uint32_t capacity) {
    if(data == NULL || capacity == 0)
        return 0;

    uint32_t irq_state = __int_off();
#ifdef KERNEL_SMP
    int32_t self = (int32_t)get_core_id();
    int nested = (_kout_owner == self);
    if(!nested) {
        mcore_lock(&_kout_spin);
        _kout_owner = self;
    }
#endif
    uint32_t size = _kout_log_count < capacity ? _kout_log_count : capacity;
    if(size > 0) {
        uint32_t start = (_kout_log_head + KOUT_LOG_CAPACITY - size) % KOUT_LOG_CAPACITY;
        uint32_t first = KOUT_LOG_CAPACITY - start;
        if(first > size)
            first = size;
        memcpy(data, _kout_log + start, first);
        if(size > first)
            memcpy(data + first, _kout_log, size - first);
    }
#ifdef KERNEL_SMP
    if(!nested) {
        _kout_owner = -1;
        mcore_unlock(&_kout_spin);
    }
#endif
    __int_on(irq_state);
    return size;
}

/* A core about to halt (fatal fault) must not leave the console lock held, or
 * every other core's printf deadlocks. Force-release if this core owns it. */
void kout_abort_release(void) {
#ifdef KERNEL_SMP
    if(_kout_owner == (int32_t)get_core_id()) {
        _kout_owner = -1;
        _kout_spin = 0;
    }
#endif
}

void kout_str(const char* s) {
    kout(s, strlen(s));
}

#define PRINTF_BUF_MAX (1024*2)
typedef struct {
    uint32_t len;
    char data[PRINTF_BUF_MAX+1];
} printf_context_t;

static void outc(char c, void* p) {
    printf_context_t *context = (printf_context_t*)p;
    if((context->len+1) >= PRINTF_BUF_MAX)
        return;
    context->data[context->len] = c;
    context->len++;
    context->data[context->len] = 0;
}

void printf(const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    printf_context_t context = {0};
    v_printf(outc, &context, format, ap);
    kout(context.data, strlen(context.data));
    va_end(ap);
}
