#ifndef EWOKSYS_TRACE_H
#define EWOKSYS_TRACE_H

#include <stdint.h>
#include <trace_abi.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * User markers in the kernel trace ring.  trace_begin()/trace_end() emit
 * paired ftrace tracing_mark_write B/E events for the calling task.
 * Returns 1 when a record was appended, 0 when user-marker capture is off,
 * and -1 on error (bad name or no trace ring).
 */
int trace_begin(const char* name);
int trace_end(void);
/* Raw trace_marker text (e.g. "B|pid|name", "E|pid", or arbitrary text).
 * This is the backend of tracefs trace_marker writes. */
int trace_mark_raw(const char* text, uint32_t length);
/* Same, but attributes the marker to task pid (0 = calling task). */
int trace_mark_raw_pid(const char* text, uint32_t length, int32_t pid);

/* Process-local fast gate: when disabled, begin/end skip the syscall. */
void trace_set_enabled(int enabled);
int trace_is_enabled(void);

/* Global capture categories (TRACE_MASK_*).  Control requires root. */
int trace_set_mask(uint32_t mask);
uint32_t trace_get_mask(void);

/* Ring access used by the trace utility / daemon.  Requires root. */
int trace_get_info(trace_info_t* info);
int trace_read(trace_read_t* request);
int trace_ack(uint64_t cursor);
int trace_clear(void);

/* Wait until every pending record has been acknowledged (mask must be 0).
 * Returns 0 on success, -1 on timeout or error. */
int trace_flush(uint64_t timeout_ns);

typedef struct trace_scope {
	int active;
} trace_scope_s;

static inline void trace_scope_cleanup(trace_scope_s* scope) {
	if (scope->active)
		(void)trace_end();
}

#define TRACE_SCOPE_JOIN_INNER(a, b) a##b
#define TRACE_SCOPE_JOIN(a, b) TRACE_SCOPE_JOIN_INNER(a, b)
#define TRACE_SCOPE(name) \
	trace_scope_s TRACE_SCOPE_JOIN(trace_scope_, __COUNTER__) \
	__attribute__((cleanup(trace_scope_cleanup), unused)) = { trace_begin(name) == 1 }

#ifdef __cplusplus
}
#endif

#endif /* EWOKSYS_TRACE_H */
