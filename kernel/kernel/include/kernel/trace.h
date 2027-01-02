#ifndef EWOKOS_KERNEL_TRACE_H
#define EWOKOS_KERNEL_TRACE_H

#include <stdint.h>

struct st_proc;

void trace_init(void);

uint64_t kernel_trace_get_mask(void);
uint64_t kernel_trace_pending(void);
int32_t kernel_trace_set_mask(uint32_t mask);

int32_t kernel_trace_marker(struct st_proc* proc, char type, const char* label);
int32_t kernel_trace_raw_marker(struct st_proc* proc, const char* text, uint32_t length);
void kernel_trace_switch(struct st_proc* prev, struct st_proc* next, int prev_queued);
void kernel_trace_wakeup(struct st_proc* target);

int64_t sys_trace(uint32_t op, uint64_t arg1, uint64_t arg2);

#endif /* EWOKOS_KERNEL_TRACE_H */
