#include <kernel/trace.h>
#include <kernel/proc.h>
#include <kernel/core.h>
#include <kernel/system.h>
#include <kernel/cap.h>
#include <mm/kalloc.h>
#include <mm/mmu.h>
#include <dev/timer.h>
#include <trace_ring.h>
#include <kstring.h>
#include <vprintf.h>
#include <stddef.h>

#define TRACE_RING_SIZE_FULL    (2U * 1024U * 1024U)
#define TRACE_RING_SIZE_MID     (512U * 1024U)
#define TRACE_RING_SIZE_SMALL   (128U * 1024U)
#define TRACE_COMM_MAX          32U

static trace_ring_s* _trace_ring = NULL;
static int32_t _trace_spin = 0;

/*
 * The trace lock is intentionally independent from proc_lock and the BKL:
 * sched_switch/sched_wakeup hooks run while those locks are held, and the
 * marker syscall runs under the BKL.  Keep the lock order BKL/proc -> trace.
 * Local IRQs are disabled so a timer interrupt on the same core cannot
 * re-enter the writer while it holds the lock.
 */
static uint32_t trace_lock(void) {
	uint32_t flags = __int_off();
	mcore_lock(&_trace_spin);
	return flags;
}

static void trace_unlock(uint32_t flags) {
	mcore_unlock(&_trace_spin);
	__int_on(flags);
}

static inline uint32_t trace_mask_value(void) {
	if (_trace_ring == NULL)
		return 0;
	/* Lock-free fast path: a stale 0 only skips an event; enabled tracing
	 * re-checks the mask under the trace lock before formatting anything. */
	return trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask);
}

static void trace_put_name(char* out, uint32_t max, const char* in, uint32_t len, int comm) {
	uint32_t i = 0;
	if (max == 0)
		return;
	if (in != NULL) {
		for (; i + 1U < max && i < len; i++) {
			unsigned char c = (unsigned char)in[i];
			out[i] = (c < ' ' || c == '|' || c == 127 || (comm && c == ' ')) ?
				'_' : (char)c;
		}
	}
	out[i] = 0;
}

/* Copy raw trace_marker text (spaces/`|' preserved; control chars masked). */
static void trace_put_raw(char* out, uint32_t max, const char* in, uint32_t len) {
	uint32_t i = 0;
	if (max == 0)
		return;
	if (in != NULL) {
		for (; i + 1U < max && i < len; i++) {
			unsigned char c = (unsigned char)in[i];
			out[i] = (c < ' ' || c == 127) ? '_' : (char)c;
		}
	}
	out[i] = 0;
}

/* Short task name for the ftrace prefix/comm fields (executable basename). */
static void trace_comm(proc_t* proc, char* out, uint32_t max) {
	if (max == 0)
		return;
	if (proc == NULL || proc->is_core_idle_proc) {
		trace_put_name(out, max, "idle", 4, 1);
		return;
	}
	const char* cmd = proc->info.cmd;
	const char* end = cmd;
	const char* base = cmd;
	while (*end != '\0' && *end != ' ')
		end++;
	for (const char* p = cmd; p < end; p++) {
		if (*p == '/')
			base = p + 1;
	}
	if (end <= base) {
		trace_put_name(out, max, "proc", 4, 1);
		return;
	}
	trace_put_name(out, max, base, (uint32_t)(end - base), 1);
}

static void trace_ids(proc_t* proc, uint32_t* pid, uint32_t* tid) {
	if (proc == NULL || proc->is_core_idle_proc) {
		*pid = 0;
		*tid = 0;
		return;
	}
	proc_t* root = proc_get_proc(proc);
	*tid = (uint32_t)proc->info.pid;
	*pid = (uint32_t)(root != NULL ? root->info.pid : proc->info.pid);
}

static uint64_t trace_now_ns(void) {
	return timer_read_sys_usec() * 1000ULL;
}

static int trace_prefix(char* line, uint32_t size, proc_t* proc) {
	char name[TRACE_COMM_MAX];
	uint32_t pid, tid;
	uint64_t now;

	trace_comm(proc, name, sizeof(name));
	trace_ids(proc, &pid, &tid);
	now = trace_now_ns();
	return snprintf(line, (int32_t)size, "%s-%u (%u) [%03u] ...1 %llu.%09llu: ",
		name, (unsigned)tid, (unsigned)pid, (unsigned)get_core_id(),
		(unsigned long long)(now / 1000000000ULL),
		(unsigned long long)(now % 1000000000ULL));
}

static int trace_append_line(trace_ring_s* ring, const char* line, int length) {
	if (length <= 0 || (uint32_t)length >= TRACE_RECORD_SIZE)
		return 0;
	return trace_ring_append(ring, line, (uint32_t)length);
}

void trace_init(void) {
	static const uint32_t sizes[] = {
		TRACE_RING_SIZE_FULL, TRACE_RING_SIZE_MID, TRACE_RING_SIZE_SMALL
	};
	for (uint32_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
		uint32_t npages = (sizes[i] + PAGE_SIZE - 1U) / PAGE_SIZE;
		void* mem = kalloc_contig(npages, 0, 0);
		if (mem == NULL)
			continue;
		uint32_t bytes = npages * PAGE_SIZE;
		memset(mem, 0, bytes);
		_trace_ring = (trace_ring_s*)mem;
		trace_ring_init(_trace_ring, bytes, 0);
		printf("kernel: trace ring ready, %u records (%u KB)\n",
			(unsigned)_trace_ring->capacity, (unsigned)(bytes / 1024U));
		return;
	}
	_trace_ring = NULL;
	printf("kernel: trace ring unavailable\n");
}

uint64_t kernel_trace_get_mask(void) {
	if (_trace_ring == NULL)
		return UINT64_MAX;
	return (uint64_t)trace_mask_value();
}

uint64_t kernel_trace_pending(void) {
	if (_trace_ring == NULL)
		return UINT64_MAX;
	uint32_t flags = trace_lock();
	uint64_t written = trace_atomic_u64_load_acquire(&_trace_ring->written);
	uint64_t persisted = trace_atomic_u64_load_acquire(&_trace_ring->persisted);
	trace_unlock(flags);
	return written > persisted ? written - persisted : 0;
}

int32_t kernel_trace_set_mask(uint32_t mask) {
	if (_trace_ring == NULL || (mask & ~TRACE_RING_MASK_ALL))
		return -1;
	uint32_t flags = trace_lock();
	uint32_t previous = trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask);
	if (mask != 0 && previous == 0 &&
	    !trace_ring_append(_trace_ring, "# trace_session_start\n",
		    sizeof("# trace_session_start\n") - 1U)) {
		trace_unlock(flags);
		return -1;
	}
	trace_atomic_u32_store_release(&_trace_ring->enabled_mask, mask);
	trace_unlock(flags);
	return 0;
}

int32_t kernel_trace_marker(proc_t* proc, char type, const char* label) {
	if (_trace_ring == NULL || proc == NULL || (type != 'B' && type != 'E'))
		return -1;
	if (!(trace_mask_value() & TRACE_MASK_USER))
		return 0;

	uint32_t flags = trace_lock();
	if (!(trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask) & TRACE_MASK_USER)) {
		trace_unlock(flags);
		return 0;
	}
	char line[TRACE_TEXT_MAX];
	char name[TRACE_NAME_MAX + 1U];
	uint32_t pid, tid;
	trace_ids(proc, &pid, &tid);
	(void)tid;
	int n = trace_prefix(line, sizeof(line), proc);
	int result = -1;
	if (n > 0 && (uint32_t)n < sizeof(line)) {
		int m;
		if (type == 'B') {
			trace_put_name(name, sizeof(name), label != NULL ? label : "",
				label != NULL ? (uint32_t)strlen(label) : 0, 0);
			m = snprintf(line + n, (int32_t)(sizeof(line) - (uint32_t)n),
				"tracing_mark_write: B|%u|%s\n", (unsigned)pid, name);
		} else {
			m = snprintf(line + n, (int32_t)(sizeof(line) - (uint32_t)n),
				"tracing_mark_write: E|%u\n", (unsigned)pid);
		}
		if (m > 0 && (uint32_t)(n + m) < sizeof(line) &&
		    trace_append_line(_trace_ring, line, n + m))
			result = 1;
	}
	trace_unlock(flags);
	return result;
}

int32_t kernel_trace_raw_marker(proc_t* proc, const char* text, uint32_t length) {
	if (_trace_ring == NULL || proc == NULL || text == NULL)
		return -1;
	if (!(trace_mask_value() & TRACE_MASK_USER))
		return 0;
	if (length > TRACE_RAW_MAX)
		length = TRACE_RAW_MAX;

	uint32_t flags = trace_lock();
	if (!(trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask) & TRACE_MASK_USER)) {
		trace_unlock(flags);
		return 0;
	}
	char line[TRACE_TEXT_MAX];
	char raw[TRACE_RAW_MAX + 1U];
	trace_put_raw(raw, sizeof(raw), text, length);
	int n = trace_prefix(line, sizeof(line), proc);
	int result = -1;
	if (n > 0 && (uint32_t)n < sizeof(line)) {
		int m = snprintf(line + n, (int32_t)(sizeof(line) - (uint32_t)n),
			"tracing_mark_write: %s\n", raw);
		if (m > 0 && (uint32_t)(n + m) < sizeof(line) &&
		    trace_append_line(_trace_ring, line, n + m))
			result = 1;
	}
	trace_unlock(flags);
	return result;
}

static char trace_switch_state(proc_t* proc, int queued) {
	if (proc != NULL && proc->info.state == ZOMBIE)
		return 'X';
	if (proc == NULL || proc->is_core_idle_proc)
		return 'R';
	if (queued && (proc->info.state == READY || proc->info.state == RUNNING))
		return 'R';
	switch (proc->info.state) {
	case READY:
	case RUNNING:
	case CREATED:
		return 'R';
	case UNUSED:
	case ZOMBIE:
		return 'X';
	default:
		return 'S';
	}
}

void kernel_trace_switch(proc_t* prev, proc_t* next, int prev_queued) {
	if (_trace_ring == NULL || prev == next)
		return;
	if (!(trace_mask_value() & TRACE_MASK_SCHED))
		return;

	uint32_t flags = trace_lock();
	if (!(trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask) & TRACE_MASK_SCHED)) {
		trace_unlock(flags);
		return;
	}

	char line[TRACE_TEXT_MAX];
	char prev_name[TRACE_COMM_MAX];
	char next_name[TRACE_COMM_MAX];
	uint32_t prev_pid, prev_tid, next_pid, next_tid;

	trace_comm(prev, prev_name, sizeof(prev_name));
	trace_comm(next, next_name, sizeof(next_name));
	trace_ids(prev, &prev_pid, &prev_tid);
	trace_ids(next, &next_pid, &next_tid);
	uint32_t prev_prio = prev != NULL ? prev->info.priority : 0;
	uint32_t next_prio = next != NULL ? next->info.priority : 0;
	int raw_state = prev != NULL ? (int)prev->info.state : (int)RUNNING;
	char state_char = trace_switch_state(prev, prev_queued);

	int n = trace_prefix(line, sizeof(line), prev);
	if (n > 0 && (uint32_t)n < sizeof(line)) {
		int m = snprintf(line + n, (int32_t)(sizeof(line) - (uint32_t)n),
			"sched_switch: prev_comm=%s prev_pid=%u prev_prio=%u prev_state=%c ==> "
			"next_comm=%s next_pid=%u next_prio=%u prev_queued=%u prev_sctx_state=%d\n",
			prev_name, (unsigned)prev_tid, (unsigned)prev_prio, state_char,
			next_name, (unsigned)next_tid, (unsigned)next_prio,
			(unsigned)(prev_queued ? 1 : 0), raw_state);
		if (m > 0 && (uint32_t)(n + m) < sizeof(line))
			(void)trace_append_line(_trace_ring, line, n + m);
	}
	(void)prev_pid;
	(void)next_pid;
	trace_unlock(flags);
}

void kernel_trace_wakeup(proc_t* target) {
	if (_trace_ring == NULL || target == NULL || target->is_core_idle_proc)
		return;
	if (!(trace_mask_value() & TRACE_MASK_SCHED))
		return;

	uint32_t flags = trace_lock();
	if (!(trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask) & TRACE_MASK_SCHED)) {
		trace_unlock(flags);
		return;
	}

	char line[TRACE_TEXT_MAX];
	char name[TRACE_COMM_MAX];
	uint32_t pid, tid;
	trace_comm(target, name, sizeof(name));
	trace_ids(target, &pid, &tid);
	(void)pid;

	proc_t* current = get_current_proc();
	int n = trace_prefix(line, sizeof(line), current);
	if (n > 0 && (uint32_t)n < sizeof(line)) {
		static const char* events[] = { "sched_waking", "sched_wakeup" };
		for (uint32_t i = 0; i < sizeof(events) / sizeof(events[0]); i++) {
			int m = snprintf(line + n, (int32_t)(sizeof(line) - (uint32_t)n),
				"%s: comm=%s pid=%u prio=%u target_cpu=%03u target_queued=1\n",
				events[i], name, (unsigned)tid, (unsigned)target->info.priority,
				(unsigned)target->info.core);
			if (m > 0 && (uint32_t)(n + m) < sizeof(line))
				(void)trace_append_line(_trace_ring, line, n + m);
		}
	}
	trace_unlock(flags);
}

static int trace_privileged(proc_t* proc) {
	if (proc == NULL)
		return 0;
	if (proc->info.uid <= 1) /* root and the 'sys' service user */
		return 1;
	return proc_cap_has(proc, CAP_ROOT, 0) ? 1 : 0;
}

int64_t sys_trace(uint32_t op, uint64_t arg1, uint64_t arg2) {
	proc_t* cproc = get_current_proc();
	if (cproc == NULL)
		return -1;

	switch (op) {
	case TRACE_OP_INFO: {
		if (_trace_ring == NULL || !trace_privileged(cproc))
			return -1;
		if (arg1 == 0 || !user_write_ok(cproc, (ewokos_addr_t)arg1, sizeof(trace_info_t)))
			return -1;
		trace_info_t info;
		memset(&info, 0, sizeof(info));
		uint32_t flags = trace_lock();
		info.written = trace_atomic_u64_load_relaxed(&_trace_ring->written);
		info.persisted = trace_atomic_u64_load_relaxed(&_trace_ring->persisted);
		info.enabled_mask = trace_atomic_u32_load_relaxed(&_trace_ring->enabled_mask);
		info.capacity = (uint32_t)_trace_ring->capacity;
		info.record_size = TRACE_RECORD_SIZE;
		uint64_t pending = info.written > info.persisted ? info.written - info.persisted : 0;
		info.lost_records = pending > info.capacity ? pending - info.capacity : 0;
		trace_unlock(flags);
		memcpy((void*)(ewokos_addr_t)arg1, &info, sizeof(info));
		return 0;
	}
	case TRACE_OP_SET_MASK:
		if (!trace_privileged(cproc) || arg1 > TRACE_MASK_ALL)
			return -1;
		return kernel_trace_set_mask((uint32_t)arg1);
	case TRACE_OP_GET_MASK:
		return (int64_t)kernel_trace_get_mask();
	case TRACE_OP_PENDING:
		return (int64_t)kernel_trace_pending();
	case TRACE_OP_MARK: {
		char type = (char)arg1;
		if (type != 'B' && type != 'E')
			return -1;
		if (type == 'E')
			return kernel_trace_marker(cproc, type, "");
		if (arg2 == 0)
			return -1;
		int32_t len = user_strnlen(cproc, (const char*)(ewokos_addr_t)arg2, TRACE_NAME_MAX + 1U);
		if (len < 0 || len > (int32_t)TRACE_NAME_MAX)
			return -1;
		if (!user_read_ok(cproc, (ewokos_addr_t)arg2, (ewokos_addr_t)len + 1U))
			return -1;
		char name[TRACE_NAME_MAX + 1U];
		memcpy(name, (const void*)(ewokos_addr_t)arg2, (uint32_t)len + 1U);
		name[len] = 0;
		return kernel_trace_marker(cproc, type, name);
	}
	case TRACE_OP_MARK_RAW: {
		if (_trace_ring == NULL || arg1 == 0)
			return -1;
		if (arg1 != (uint64_t)(ewokos_addr_t)arg1)
			return -1;
		trace_raw_mark_t raw;
		if (!user_read_ok(cproc, (ewokos_addr_t)arg1, sizeof(raw)))
			return -1;
		memcpy(&raw, (const void*)(ewokos_addr_t)arg1, sizeof(raw));
		if (raw.length == 0 || raw.length > TRACE_RAW_MAX)
			return -1;
		if (raw.buffer != (uint64_t)(ewokos_addr_t)raw.buffer)
			return -1;
		ewokos_addr_t ptr = (ewokos_addr_t)raw.buffer;
		if (!user_read_ok(cproc, ptr, (ewokos_addr_t)raw.length))
			return -1;
		proc_t* target = cproc;
		if (raw.pid > 0 && (int32_t)cproc->info.pid != raw.pid) {
			if (!trace_privileged(cproc))
				return -1;
			proc_t* attributed = proc_get(raw.pid);
			if (attributed != NULL)
				target = attributed;
		}
		char text[TRACE_RAW_MAX];
		memcpy(text, (const void*)ptr, (uint32_t)raw.length);
		return kernel_trace_raw_marker(target, text, (uint32_t)raw.length);
	}
	case TRACE_OP_READ: {
		if (_trace_ring == NULL || !trace_privileged(cproc) || arg1 == 0)
			return -1;
		if (!user_read_ok(cproc, (ewokos_addr_t)arg1, sizeof(trace_read_t)) ||
		    !user_write_ok(cproc, (ewokos_addr_t)arg1, sizeof(trace_read_t)))
			return -1;
		trace_read_t req;
		memcpy(&req, (const void*)(ewokos_addr_t)arg1, sizeof(req));
		if (req.capacity > 64ULL * 1024ULL * 1024ULL)
			return -1;
		if (req.buffer != (uint64_t)(ewokos_addr_t)req.buffer)
			return -1;
		ewokos_addr_t ubuf = (ewokos_addr_t)req.buffer;
		if (req.capacity != 0 &&
		    (ubuf == 0 || !user_write_ok(cproc, ubuf, (ewokos_addr_t)req.capacity)))
			return -1;

		uint32_t flags = trace_lock();
		uint64_t written = trace_atomic_u64_load_acquire(&_trace_ring->written);
		uint64_t before = trace_atomic_u64_load_relaxed(&_trace_ring->persisted);
		if (before > written)
			before = written;
		uint64_t cursor = before;
		uint64_t lost = 0;
		uint64_t bytes = 0;
		if (req.capacity != 0) {
			bytes = trace_ring_copy(_trace_ring, &cursor, (char*)ubuf,
				req.capacity, &lost);
		} else {
			uint64_t oldest = written > _trace_ring->capacity ?
				written - _trace_ring->capacity : 0;
			if (before < oldest) {
				cursor = oldest;
				lost = oldest - before;
			}
		}
		uint64_t advanced = cursor > before ? cursor - before : 0;
		req.cursor = cursor;
		req.lost = lost;
		req.bytes = (int64_t)bytes;
		req.records = (uint32_t)(advanced >= lost ? advanced - lost : 0);
		req.reserved = 0;
		trace_unlock(flags);
		memcpy((void*)(ewokos_addr_t)arg1, &req, sizeof(req));
		return 0;
	}
	case TRACE_OP_ACK: {
		if (_trace_ring == NULL || !trace_privileged(cproc))
			return -1;
		uint32_t flags = trace_lock();
		uint64_t written = trace_atomic_u64_load_acquire(&_trace_ring->written);
		uint64_t cursor = arg1 > written ? written : arg1;
		uint64_t persisted = trace_atomic_u64_load_relaxed(&_trace_ring->persisted);
		if (cursor > persisted)
			trace_atomic_u64_store_release(&_trace_ring->persisted, cursor);
		trace_unlock(flags);
		return 0;
	}
	case TRACE_OP_CLEAR: {
		if (_trace_ring == NULL || !trace_privileged(cproc))
			return -1;
		uint32_t flags = trace_lock();
		uint64_t written = trace_atomic_u64_load_acquire(&_trace_ring->written);
		trace_atomic_u64_store_release(&_trace_ring->persisted, written);
		trace_unlock(flags);
		return 0;
	}
	default:
		return -1;
	}
}
