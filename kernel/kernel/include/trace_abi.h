#ifndef EWOKOS_TRACE_ABI_H
#define EWOKOS_TRACE_ABI_H

#include <stdint.h>

/*
 * User-visible ABI of the EwokOS trace ring (SYS_TRACE).
 *
 * The kernel keeps a fixed-size ring of ftrace-text records.  Mask bit
 * TRACE_MASK_USER enables user markers (tracing_mark_write B/E) and
 * TRACE_MASK_SCHED enables sched_switch / sched_waking / sched_wakeup
 * events.  All text lines follow the Linux ftrace text layout so tools such
 * as Perfetto understand the exported stream.
 */
#define TRACE_MASK_USER   1U
#define TRACE_MASK_SCHED  2U
#define TRACE_MASK_ALL    (TRACE_MASK_USER | TRACE_MASK_SCHED)

#define TRACE_OP_INFO     0U
#define TRACE_OP_SET_MASK 1U
#define TRACE_OP_GET_MASK 2U
#define TRACE_OP_PENDING  3U
#define TRACE_OP_MARK     4U
#define TRACE_OP_READ     5U
#define TRACE_OP_ACK      6U
#define TRACE_OP_CLEAR    7U
#define TRACE_OP_MARK_RAW 8U

#define TRACE_MARK_BEGIN  'B'
#define TRACE_MARK_END    'E'

#define TRACE_NAME_MAX    127U
#define TRACE_RAW_MAX     384U
#define TRACE_RECORD_SIZE 512U

/* SYS_TRACE(TRACE_OP_INFO, &info, 0): snapshot of the kernel ring. */
typedef struct trace_info {
	uint64_t written;      /* records produced since boot */
	uint64_t persisted;    /* records acknowledged by the reader */
	uint64_t lost_records; /* pending records already overwritten */
	uint32_t enabled_mask;
	uint32_t capacity;     /* ring capacity in records */
	uint32_t record_size;  /* bytes per record slot */
	uint32_t reserved;
} trace_info_t;

/*
 * SYS_TRACE(TRACE_OP_MARK_RAW, &raw, 0): append raw trace_marker text.
 * `pid` attributes the marker to that task (the tracefs writer, used by
 * tracefsd); 0 means the calling task.  Only privileged callers may
 * attribute a marker to another task.
 */
typedef struct trace_raw_mark {
	uint64_t buffer;   /* in: user virtual address of the text */
	uint64_t length;   /* in: bytes of text, <= TRACE_RAW_MAX */
	int32_t  pid;      /* in: attributing task pid, or 0 for the caller */
	uint32_t reserved;
} trace_raw_mark_t;

/*
 * SYS_TRACE(TRACE_OP_READ, &request, 0): copy unacknowledged records into
 * request.buffer without advancing persisted.  After the buffer has been
 * written to storage (or otherwise handled) call SYS_TRACE(TRACE_OP_ACK,
 * request.cursor, 0) to acknowledge everything up to cursor.  If the ring
 * overwrote records before the reader caught up, request.lost counts them
 * and request.cursor skips past the gap.
 */
typedef struct trace_read {
	uint64_t cursor;   /* out: next record index to acknowledge */
	uint64_t lost;     /* out: overwritten records skipped before cursor */
	uint64_t capacity; /* in: bytes available in buffer */
	int64_t  bytes;    /* out: bytes copied */
	uint64_t buffer;   /* in: user virtual address of the output buffer */
	uint32_t records;  /* out: records copied (does not include lost) */
	uint32_t reserved;
} trace_read_t;

#endif /* EWOKOS_TRACE_ABI_H */
