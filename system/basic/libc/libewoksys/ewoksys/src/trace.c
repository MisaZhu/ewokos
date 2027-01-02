#include <ewoksys/trace.h>
#include <ewoksys/syscall.h>
#include <ewoksys/kernel_tic.h>
#include <string.h>

static uint32_t _local_enabled = 1;

int trace_begin(const char* name) {
	if (!__atomic_load_n(&_local_enabled, __ATOMIC_RELAXED))
		return 0;
	if (name == NULL)
		return -1;
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_MARK,
		(ewokos_addr_t)TRACE_MARK_BEGIN, (ewokos_addr_t)name);
}

int trace_end(void) {
	if (!__atomic_load_n(&_local_enabled, __ATOMIC_RELAXED))
		return 0;
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_MARK,
		(ewokos_addr_t)TRACE_MARK_END, 0);
}

static int _trace_mark_raw_attr(const char* text, uint32_t length, int32_t pid) {
	if (text == NULL || length == 0)
		return -1;
	if (!__atomic_load_n(&_local_enabled, __ATOMIC_RELAXED))
		return 0;
	trace_raw_mark_t raw;
	memset(&raw, 0, sizeof(raw));
	raw.buffer = (uint64_t)(uintptr_t)text;
	raw.length = length;
	raw.pid = pid;
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_MARK_RAW,
		(ewokos_addr_t)&raw, 0);
}

int trace_mark_raw(const char* text, uint32_t length) {
	return _trace_mark_raw_attr(text, length, 0);
}

int trace_mark_raw_pid(const char* text, uint32_t length, int32_t pid) {
	return _trace_mark_raw_attr(text, length, pid);
}

void trace_set_enabled(int enabled) {
	__atomic_store_n(&_local_enabled, enabled != 0 ? 1U : 0U, __ATOMIC_RELAXED);
}

static uint32_t trace_mask_syscall(void) {
	ewokos_addr_t r = syscall3(SYS_TRACE, TRACE_OP_GET_MASK, 0, 0);
	if (r == (ewokos_addr_t)-1)
		return 0;
	uint64_t mask = (uint64_t)r;
	return mask > TRACE_MASK_ALL ? 0 : (uint32_t)mask;
}

int trace_is_enabled(void) {
	return __atomic_load_n(&_local_enabled, __ATOMIC_RELAXED) &&
		(trace_mask_syscall() & TRACE_MASK_USER);
}

int trace_set_mask(uint32_t mask) {
	if (mask > TRACE_MASK_ALL)
		return -1;
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_SET_MASK,
		(ewokos_addr_t)mask, 0);
}

uint32_t trace_get_mask(void) {
	return trace_mask_syscall();
}

int trace_get_info(trace_info_t* info) {
	if (info == NULL)
		return -1;
	memset(info, 0, sizeof(*info));
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_INFO,
		(ewokos_addr_t)info, 0);
}

int trace_read(trace_read_t* request) {
	if (request == NULL)
		return -1;
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_READ,
		(ewokos_addr_t)request, 0);
}

int trace_ack(uint64_t cursor) {
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_ACK,
		(ewokos_addr_t)cursor, 0);
}

int trace_clear(void) {
	return (int)(int64_t)syscall3(SYS_TRACE, TRACE_OP_CLEAR, 0, 0);
}

int trace_flush(uint64_t timeout_ns) {
	trace_info_t info;
	if (trace_get_info(&info) != 0)
		return -1;
	if (info.enabled_mask != 0)
		return -1;
	uint64_t start = 0;
	if (kernel_tic_nsec(&start) != 0)
		return -1;
	for (;;) {
		if (trace_get_info(&info) != 0)
			return -1;
		if (info.written <= info.persisted)
			return 0;
		uint64_t now = 0;
		if (kernel_tic_nsec(&now) != 0)
			return -1;
		if (now - start >= timeout_ns)
			return -1;
		uint64_t delay = timeout_ns - (now - start);
		if (delay > 10ULL * 1000ULL * 1000ULL)
			delay = 10ULL * 1000ULL * 1000ULL;
		uint64_t usec = delay / 1000ULL;
		if (usec == 0)
			usec = 1;
		(void)syscall1(SYS_USLEEP, (ewokos_addr_t)usec);
	}
}
