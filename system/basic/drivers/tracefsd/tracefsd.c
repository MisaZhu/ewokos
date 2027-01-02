/*
 * tracefsd - a tracefs-style view of the EwokOS kernel trace ring.
 *
 * Mounted at /sys/kernel/tracing, it exposes the familiar ftrace files:
 *   trace_marker, trace, trace_pipe, tracing_on, current_tracer,
 *   available_tracers, trace_clock, buffer_size_kb, set_event,
 *   events/enable, events/sched/enable and per-event enable files under
 *   events/sched/{sched_switch,sched_wakeup,sched_waking}/enable.
 *
 * The kernel ring stays the source of truth.  A loop_step drains pending
 * records into a bounded in-process ftrace text buffer; trace reads take a
 * snapshot (non-consuming) and trace_pipe consumes it (blocking when empty).
 * Writes of tracing_on / events enables are translated to the kernel masks.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <unistd.h>
#include <errno.h>
#include <ewoksys/vfs.h>
#include <ewoksys/vdevice.h>
#include <ewoksys/fsinfo.h>
#include <ewoksys/trace.h>

#define TFS_BUF_MAX      (128U * 1024U * 1024U)
#define TFS_BUF_FALLBACK (16U * 1024U * 1024U)
#define TFS_BUF_SMALL    (4U * 1024U * 1024U)
#define TFS_IO_CHUNK     (16U * 1024U)
#define TFS_RAW_CHUNK    384U

enum {
	TFS_ROOT = 0,
	TFS_FILE_TRACE_MARKER,
	TFS_FILE_TRACE,
	TFS_FILE_TRACE_PIPE,
	TFS_FILE_TRACING_ON,
	TFS_FILE_CURRENT_TRACER,
	TFS_FILE_AVAILABLE_TRACERS,
	TFS_FILE_TRACE_CLOCK,
	TFS_FILE_BUFFER_SIZE_KB,
	TFS_FILE_SET_EVENT,
	TFS_DIR_EVENTS,
	TFS_FILE_EVENTS_ENABLE,
	TFS_DIR_SCHED,
	TFS_FILE_SCHED_ENABLE,
	TFS_DIR_SCHED_SWITCH,
	TFS_FILE_SCHED_SWITCH_ENABLE,
	TFS_DIR_SCHED_WAKEUP,
	TFS_FILE_SCHED_WAKEUP_ENABLE,
	TFS_DIR_SCHED_WAKING,
	TFS_FILE_SCHED_WAKING_ENABLE
};

typedef struct {
	const char* name;
	uint32_t type;
	uint32_t id;
	uint16_t mode;
} tfs_entry_t;

static const tfs_entry_t _root_entries[] = {
	{ "trace_marker", FS_TYPE_FILE, TFS_FILE_TRACE_MARKER, 0200 },
	{ "trace", FS_TYPE_FILE, TFS_FILE_TRACE, 0644 },
	{ "trace_pipe", FS_TYPE_FILE, TFS_FILE_TRACE_PIPE, 0444 },
	{ "tracing_on", FS_TYPE_FILE, TFS_FILE_TRACING_ON, 0644 },
	{ "current_tracer", FS_TYPE_FILE, TFS_FILE_CURRENT_TRACER, 0644 },
	{ "available_tracers", FS_TYPE_FILE, TFS_FILE_AVAILABLE_TRACERS, 0444 },
	{ "trace_clock", FS_TYPE_FILE, TFS_FILE_TRACE_CLOCK, 0644 },
	{ "buffer_size_kb", FS_TYPE_FILE, TFS_FILE_BUFFER_SIZE_KB, 0444 },
	{ "set_event", FS_TYPE_FILE, TFS_FILE_SET_EVENT, 0644 },
	{ "events", FS_TYPE_DIR, TFS_DIR_EVENTS, 0755 },
};

static const tfs_entry_t _events_entries[] = {
	{ "enable", FS_TYPE_FILE, TFS_FILE_EVENTS_ENABLE, 0644 },
	{ "sched", FS_TYPE_DIR, TFS_DIR_SCHED, 0755 },
};

static const tfs_entry_t _sched_entries[] = {
	{ "enable", FS_TYPE_FILE, TFS_FILE_SCHED_ENABLE, 0644 },
	{ "sched_switch", FS_TYPE_DIR, TFS_DIR_SCHED_SWITCH, 0755 },
	{ "sched_wakeup", FS_TYPE_DIR, TFS_DIR_SCHED_WAKEUP, 0755 },
	{ "sched_waking", FS_TYPE_DIR, TFS_DIR_SCHED_WAKING, 0755 },
};

static const tfs_entry_t _sched_switch_entries[] = {
	{ "enable", FS_TYPE_FILE, TFS_FILE_SCHED_SWITCH_ENABLE, 0644 },
};

static const tfs_entry_t _sched_wakeup_entries[] = {
	{ "enable", FS_TYPE_FILE, TFS_FILE_SCHED_WAKEUP_ENABLE, 0644 },
};

static const tfs_entry_t _sched_waking_entries[] = {
	{ "enable", FS_TYPE_FILE, TFS_FILE_SCHED_WAKING_ENABLE, 0644 },
};

static const char _trace_header[] =
	"# tracer: nop\n"
	"# EwokOS ftrace text v1; clock: monotonic\n";

static char* _trace_buf;
static uint32_t _trace_cap;
static uint32_t _trace_len;
static uint64_t _trace_dropped;
static char* _io_buf;
static ewokos_addr_t _pipe_node;
static int _tracing_on;
static int _sched_on;
static int _need_drain;

static int tfs_is_dir(uint32_t id) {
	return id == TFS_DIR_EVENTS || id == TFS_DIR_SCHED ||
		id == TFS_DIR_SCHED_SWITCH || id == TFS_DIR_SCHED_WAKEUP ||
		id == TFS_DIR_SCHED_WAKING;
}

static uint16_t tfs_mode(uint32_t id) {
	switch (id) {
	case TFS_FILE_TRACE_MARKER:
		return 0200;
	case TFS_FILE_TRACE:
	case TFS_FILE_TRACING_ON:
	case TFS_FILE_CURRENT_TRACER:
	case TFS_FILE_TRACE_CLOCK:
	case TFS_FILE_SET_EVENT:
	case TFS_FILE_EVENTS_ENABLE:
	case TFS_FILE_SCHED_ENABLE:
	case TFS_FILE_SCHED_SWITCH_ENABLE:
	case TFS_FILE_SCHED_WAKEUP_ENABLE:
	case TFS_FILE_SCHED_WAKING_ENABLE:
		return 0644;
	case TFS_FILE_TRACE_PIPE:
	case TFS_FILE_AVAILABLE_TRACERS:
	case TFS_FILE_BUFFER_SIZE_KB:
		return 0444;
	}
	if (tfs_is_dir(id))
		return 0755;
	return 0600;
}

static void tfs_fill(fsinfo_t* fi, const tfs_entry_t* e) {
	memset(fi, 0, sizeof(*fi));
	strncpy(fi->name, e->name, FS_NODE_NAME_MAX - 1U);
	fi->type = e->type;
	fi->data = e->id;
	fi->stat.mode = e->mode;
	fi->stat.uid = 0;
	fi->stat.gid = 0;
	fi->stat.links_count = (e->type == FS_TYPE_DIR) ? 2 : 1;
	fi->stat.size = (e->type == FS_TYPE_DIR) ? 1024 : 0;
}

static void tfs_buffer_reset(void) {
	_trace_len = 0;
	_trace_dropped = 0;
}

/* Drop whole oldest lines so a reader never starts in the middle of a record. */
static uint32_t tfs_align_drop(uint32_t drop) {
	if (drop >= _trace_len)
		return _trace_len;
	while (drop < _trace_len && _trace_buf[drop] != '\n')
		drop++;
	if (drop < _trace_len)
		drop++;
	return drop;
}

static void tfs_buffer_append(const char* data, uint32_t len) {
	if (_trace_buf == NULL || _trace_cap == 0 || len == 0 || data == NULL)
		return;
	if (len > _trace_cap) {
		data += len - _trace_cap;
		len = _trace_cap;
	}
	const uint32_t notice_max = 96U;
	if ((uint64_t)_trace_len + len + notice_max > _trace_cap) {
		uint32_t need = (uint32_t)((uint64_t)_trace_len + len + notice_max - _trace_cap);
		uint32_t drop = need;
		if (drop < _trace_len / 2U)
			drop = _trace_len / 2U;
		if (drop > _trace_len)
			drop = _trace_len;
		drop = tfs_align_drop(drop);
		if (drop != 0) {
			memmove(_trace_buf, _trace_buf + drop, _trace_len - drop);
			_trace_len -= drop;
			_trace_dropped += drop;
		}
		char notice[96];
		int n = snprintf(notice, sizeof(notice),
			"# trace_buffer overwritten_bytes=%llu\n",
			(unsigned long long)_trace_dropped);
		if (n > 0 && (uint32_t)n + _trace_len + len <= _trace_cap) {
			memmove(_trace_buf + n, _trace_buf, _trace_len);
			memcpy(_trace_buf, notice, (size_t)n);
			_trace_len += (uint32_t)n;
		}
	}
	if ((uint64_t)_trace_len + len > _trace_cap) {
		uint32_t drop = (uint32_t)((uint64_t)_trace_len + len - _trace_cap);
		if (drop > _trace_len)
			drop = _trace_len;
		drop = tfs_align_drop(drop);
		memmove(_trace_buf, _trace_buf + drop, _trace_len - drop);
		_trace_len -= drop;
		_trace_dropped += drop;
	}
	memcpy(_trace_buf + _trace_len, data, len);
	_trace_len += len;
}

static fsinfo_t* tfs_kids(vdevice_t* dev, fsinfo_t* info_dir, uint32_t* num, void* p) {
	(void)dev; (void)p;
	if (num == NULL)
		return NULL;
	*num = 0;
	if (info_dir == NULL || !FS_IS_TYPE(info_dir->type, FS_TYPE_DIR))
		return NULL;

	const tfs_entry_t* entries = NULL;
	uint32_t count = 0;
	switch (info_dir->data) {
	case TFS_ROOT:
		entries = _root_entries; count = sizeof(_root_entries)/sizeof(_root_entries[0]); break;
	case TFS_DIR_EVENTS:
		entries = _events_entries; count = sizeof(_events_entries)/sizeof(_events_entries[0]); break;
	case TFS_DIR_SCHED:
		entries = _sched_entries; count = sizeof(_sched_entries)/sizeof(_sched_entries[0]); break;
	case TFS_DIR_SCHED_SWITCH:
		entries = _sched_switch_entries; count = sizeof(_sched_switch_entries)/sizeof(_sched_switch_entries[0]); break;
	case TFS_DIR_SCHED_WAKEUP:
		entries = _sched_wakeup_entries; count = sizeof(_sched_wakeup_entries)/sizeof(_sched_wakeup_entries[0]); break;
	case TFS_DIR_SCHED_WAKING:
		entries = _sched_waking_entries; count = sizeof(_sched_waking_entries)/sizeof(_sched_waking_entries[0]); break;
	default:
		entries = NULL; count = 0; break;
	}
	fsinfo_t* kids = (fsinfo_t*)calloc(count ? count : 1U, sizeof(fsinfo_t));
	if (kids == NULL)
		return NULL;
	for (uint32_t i = 0; i < count; i++)
		tfs_fill(&kids[i], &entries[i]);
	*num = count;
	return kids;
}

static uint32_t tfs_value(uint32_t id, char* buf, uint32_t cap) {
	if (buf == NULL || cap == 0)
		return 0;
	buf[0] = 0;
	switch (id) {
	case TFS_FILE_TRACING_ON:
		return (uint32_t)snprintf(buf, cap, "%d\n", _tracing_on ? 1 : 0);
	case TFS_FILE_CURRENT_TRACER:
		return (uint32_t)snprintf(buf, cap, "nop\n");
	case TFS_FILE_AVAILABLE_TRACERS:
		return (uint32_t)snprintf(buf, cap, "nop\n");
	case TFS_FILE_TRACE_CLOCK:
		return (uint32_t)snprintf(buf, cap, "mono\n");
	case TFS_FILE_BUFFER_SIZE_KB: {
		trace_info_t info;
		uint32_t kb = 0;
		if (trace_get_info(&info) == 0)
			kb = (info.capacity * info.record_size) / 1024U;
		return (uint32_t)snprintf(buf, cap, "%u\n", (unsigned)kb);
	}
	case TFS_FILE_SET_EVENT:
		if (_sched_on)
			return (uint32_t)snprintf(buf, cap,
				"sched:sched_switch\nsched:sched_wakeup\nsched:sched_waking\n");
		return 0;
	case TFS_FILE_EVENTS_ENABLE:
	case TFS_FILE_SCHED_ENABLE:
	case TFS_FILE_SCHED_SWITCH_ENABLE:
	case TFS_FILE_SCHED_WAKEUP_ENABLE:
	case TFS_FILE_SCHED_WAKING_ENABLE:
		return (uint32_t)snprintf(buf, cap, "%d\n", _sched_on ? 1 : 0);
	default:
		return 0;
	}
}

static uint32_t tfs_file_size(uint32_t id) {
	if (id == TFS_FILE_TRACE)
		return (uint32_t)(sizeof(_trace_header) - 1U) + _trace_len;
	if (id == TFS_FILE_TRACE_PIPE)
		return _trace_len;
	char tmp[512];
	return tfs_value(id, tmp, sizeof(tmp));
}

static int tfs_stat(vdevice_t* dev, int from_pid, fsinfo_t* info, node_stat_t* stat, void* p) {
	(void)dev; (void)from_pid; (void)p;
	if (info == NULL || stat == NULL)
		return -1;
	memset(stat, 0, sizeof(*stat));
	uint32_t id = (uint32_t)info->data;
	if (tfs_is_dir(id)) {
		stat->mode = 0755;
		stat->size = 1024;
		stat->links_count = 2;
	}
	else {
		stat->mode = tfs_mode(id);
		stat->size = tfs_file_size(id);
		stat->links_count = 1;
	}
	stat->uid = 0;
	stat->gid = 0;
	return 0;
}

static int tfs_copy_out(void* buf, int size, off_t offset, const char* data, uint32_t len) {
	if (buf == NULL || data == NULL || size <= 0)
		return 0;
	if (offset < 0)
		offset = 0;
	if ((uint64_t)offset >= len)
		return 0;
	uint32_t n = len - (uint32_t)offset;
	if (n > (uint32_t)size)
		n = (uint32_t)size;
	memcpy(buf, data + offset, n);
	return (int)n;
}

static void tfs_drain(void);

static int tfs_read(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
		void* buf, int size, off_t offset, void* p) {
	(void)dev; (void)fd; (void)from_pid; (void)p;
	if (info == NULL || buf == NULL || size <= 0)
		return 0;
	uint32_t id = (uint32_t)info->data;
	if (id == TFS_FILE_TRACE || id == TFS_FILE_TRACE_PIPE)
		tfs_drain();
	if (id == TFS_FILE_TRACE) {
		uint32_t hlen = (uint32_t)(sizeof(_trace_header) - 1U);
		uint32_t total = hlen + _trace_len;
		if (offset < 0)
			offset = 0;
		if ((uint64_t)offset >= total)
			return 0;
		uint32_t n = total - (uint32_t)offset;
		if (n > (uint32_t)size)
			n = (uint32_t)size;
		uint32_t done = 0;
		uint32_t off = (uint32_t)offset;
		if (off < hlen) {
			uint32_t c = hlen - off;
			if (c > n)
				c = n;
			memcpy(buf, _trace_header + off, c);
			done = c;
			off += c;
		}
		if (done < n)
			memcpy((char*)buf + done, _trace_buf + (off - hlen), n - done);
		return (int)n;
	}
	if (id == TFS_FILE_TRACE_PIPE) {
		_pipe_node = info->node;
		if (_trace_len == 0)
			return VFS_ERR_RETRY;
		uint32_t n = _trace_len;
		if (n > (uint32_t)size)
			n = (uint32_t)size;
		memcpy(buf, _trace_buf, n);
		if (n < _trace_len)
			memmove(_trace_buf, _trace_buf + n, _trace_len - n);
		_trace_len -= n;
		return (int)n;
	}
	char tmp[512];
	uint32_t len = tfs_value(id, tmp, sizeof(tmp));
	if (len == 0)
		return 0;
	return tfs_copy_out(buf, size, offset, tmp, len);
}

static int tfs_apply_mask(void) {
	uint32_t mask = 0;
	if (_tracing_on) {
		mask |= TRACE_MASK_USER;
		if (_sched_on)
			mask |= TRACE_MASK_SCHED;
	}
	return trace_set_mask(mask);
}

static int tfs_parse_bool(const char* s, int* out) {
	while (*s == ' ' || *s == '\t')
		s++;
	if (*s == '1')
		*out = 1;
	else if (*s == '0')
		*out = 0;
	else
		return -1;
	s++;
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	if (*s != '\0')
		return -1;
	return 0;
}

static int tfs_marker_write(const char* data, int size, int32_t from_pid) {
	int pos = 0;
	while (pos < size) {
		int end = pos;
		while (end < size && data[end] != '\n' && end - pos < (int)TFS_RAW_CHUNK)
			end++;
		int n = end - pos;
		if (n > 0) {
			char line[TFS_RAW_CHUNK];
			int copy = n;
			while (copy > 0 && (data[pos + copy - 1] == '\r'))
				copy--;
			if (copy > 0) {
				memcpy(line, data + pos, (size_t)copy);
				if (trace_mark_raw_pid(line, (uint32_t)copy, from_pid) < 0)
					return -1;
			}
		}
		if (end < size && data[end] == '\n')
			end++;
		if (end == pos)
			end++;
		pos = end;
	}
	return size;
}

static int tfs_write(vdevice_t* dev, int fd, int from_pid, fsinfo_t* info,
		const void* buf, int size, off_t offset, void* p) {
	(void)dev; (void)fd; (void)offset; (void)p;
	if (info == NULL || buf == NULL || size < 0)
		return -1;
	uint32_t id = (uint32_t)info->data;
	if (id == TFS_FILE_TRACE_MARKER)
		return (tfs_marker_write((const char*)buf, size, from_pid) < 0) ? -1 : size;

	char arg[128];
	if (size >= (int)sizeof(arg))
		return -1;
	memcpy(arg, buf, (size_t)size);
	arg[size] = 0;
	char* s = arg;
	while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
		s++;
	char* e = s + strlen(s);
	while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\n' || e[-1] == '\r'))
		*--e = 0;

	switch (id) {
	case TFS_FILE_TRACE:
		if (trace_clear() != 0)
			return -1;
		tfs_buffer_reset();
		return size;
	case TFS_FILE_TRACING_ON: {
		int on;
		if (tfs_parse_bool(s, &on) != 0)
			return -1;
		int old = _tracing_on;
		_tracing_on = on;
		if (tfs_apply_mask() != 0) {
			_tracing_on = old;
			return -1;
		}
		if (!on)
			_need_drain = 1; /* collect the final records after stopping */
		return size;
	}
	case TFS_FILE_CURRENT_TRACER:
		if (strcmp(s, "nop") != 0)
			return -1;
		return size;
	case TFS_FILE_TRACE_CLOCK:
		if (strcmp(s, "mono") != 0)
			return -1;
		return size;
	case TFS_FILE_SET_EVENT: {
		int old = _sched_on;
		if (strcmp(s, "none") == 0 || strcmp(s, "0") == 0)
			_sched_on = 0;
		else if (strstr(s, "sched:sched_switch") != NULL ||
		         strstr(s, "sched:sched_wakeup") != NULL ||
		         strstr(s, "sched:sched_waking") != NULL ||
		         strstr(s, "sched:*") != NULL)
			_sched_on = 1;
		else
			return -1;
		if (tfs_apply_mask() != 0) {
			_sched_on = old;
			return -1;
		}
		return size;
	}
	case TFS_FILE_EVENTS_ENABLE:
	case TFS_FILE_SCHED_ENABLE:
	case TFS_FILE_SCHED_SWITCH_ENABLE:
	case TFS_FILE_SCHED_WAKEUP_ENABLE:
	case TFS_FILE_SCHED_WAKING_ENABLE: {
		int on;
		if (tfs_parse_bool(s, &on) != 0)
			return -1;
		int old = _sched_on;
		_sched_on = on;
		if (tfs_apply_mask() != 0) {
			_sched_on = old;
			return -1;
		}
		return size;
	}
	default:
		errno = EACCES;
		return -1;
	}
}

static uint32_t tfs_check_poll(vdevice_t* dev, int fd, int from_pid,
		fsinfo_t* info, void* p) {
	(void)dev; (void)fd; (void)from_pid; (void)p;
	if (info != NULL && (uint32_t)info->data == TFS_FILE_TRACE_PIPE && _trace_len > 0)
		return VFS_EVT_RD;
	return 0;
}

/* Drain the kernel ring into the local ftrace text buffer. */
static void tfs_drain(void) {
	if (_io_buf == NULL)
		return;
	for (int i = 0; i < 64; i++) {
		trace_info_t info;
		if (trace_get_info(&info) != 0)
			return;
		if (info.written <= info.persisted)
			return;
		trace_read_t req;
		memset(&req, 0, sizeof(req));
		req.buffer = (uint64_t)(uintptr_t)_io_buf;
		req.capacity = TFS_IO_CHUNK;
		if (trace_read(&req) != 0)
			return;
		uint32_t before = _trace_len;
		if (req.lost != 0) {
			char gap[128];
			int n = snprintf(gap, sizeof(gap),
				"# trace_ring overwritten_records=%llu\n",
				(unsigned long long)req.lost);
			if (n > 0)
				tfs_buffer_append(gap, (uint32_t)n);
		}
		if (req.bytes > 0)
			tfs_buffer_append(_io_buf, (uint32_t)req.bytes);
		if (trace_ack(req.cursor) != 0)
			return;
		if (before == 0 && _trace_len > 0 && _pipe_node != 0)
			vfs_wakeup(_pipe_node, VFS_EVT_RD);
		if (req.bytes == 0 && req.lost == 0)
			return;
	}
}

static int tfs_loop(vdevice_t* dev, void* p) {
	(void)dev; (void)p;
	int active = _tracing_on || _need_drain;
	if (active) {
		tfs_drain();
		trace_info_t info;
		_need_drain = (trace_get_info(&info) == 0 &&
			info.written > info.persisted) ? 1 : 0;
		usleep(10000);
	}
	else {
		usleep(50000);
	}
	return 0;
}

int main(int argc, char** argv) {
	const char* mnt_point = (argc > 1) ? argv[1] : "/sys/kernel/tracing";
	_trace_buf = (char*)malloc(TFS_BUF_MAX);
	_trace_cap = TFS_BUF_MAX;
	if (_trace_buf == NULL) {
		_trace_buf = (char*)malloc(TFS_BUF_FALLBACK);
		_trace_cap = TFS_BUF_FALLBACK;
	}
	if (_trace_buf == NULL) {
		_trace_buf = (char*)malloc(TFS_BUF_SMALL);
		_trace_cap = TFS_BUF_SMALL;
	}
	_io_buf = (char*)malloc(TFS_IO_CHUNK);
	if (_trace_buf == NULL || _io_buf == NULL) {
		printf("tracefsd: out of memory\n");
		return -1;
	}

	trace_info_t info;
	if (trace_get_info(&info) == 0) {
		_tracing_on = (info.enabled_mask != 0);
		_sched_on = ((info.enabled_mask & TRACE_MASK_SCHED) != 0);
		_need_drain = (_tracing_on || info.written > info.persisted) ? 1 : 0;
	}
	else {
		printf("tracefsd: trace ring unavailable\n");
		_tracing_on = 0;
		_sched_on = 0;
	}

	vdevice_t dev;
	memset(&dev, 0, sizeof(dev));
	strcpy(dev.desc, "tracefs");
	dev.kids = tfs_kids;
	dev.stat = tfs_stat;
	dev.read = tfs_read;
	dev.write = tfs_write;
	dev.check_poll_events = tfs_check_poll;
	dev.loop_step = tfs_loop;

	printf("tracefsd: mounted at %s\n", mnt_point);
	device_run(&dev, mnt_point, FS_TYPE_DIR, 0755, false);
	free(_io_buf);
	free(_trace_buf);
	return 0;
}
